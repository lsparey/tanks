#include "scene/Mortar.h"
#include "scene/OpponentAI.h"
#include "scene/Projectile.h"

#include <cctype>
#include <cmath>
#include <stdexcept>
#include <string>

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

int main() {
    // The gun's elevation: a shell sent off at it passes through the point asked for.
    for (float distance : {15.0f, 60.0f, 140.0f})
        for (float rise : {-12.0f, 0.0f, 15.0f}) {
            constexpr float kSpeed = 45.0f * Projectile::kPace;
            const auto elevation = OpponentAI::elevationFor(distance, rise, Projectile::kGravity, kSpeed);
            require(elevation.has_value(), "The gun reaches across the map");
            Projectile shell;
            shell.position = shell.previousPosition = {0, 0, 0};
            shell.velocity = {0.0f, kSpeed * std::sin(*elevation), kSpeed * std::cos(*elevation)};
            while (shell.position.z < distance) shell.update(1.0f / 960.0f);
            const float t = (distance - shell.previousPosition.z) / (shell.position.z - shell.previousPosition.z);
            require(std::abs(glm::mix(shell.previousPosition.y, shell.position.y, t) - rise) < 0.03f, "The solved elevation goes through the target");
        }
    require(!OpponentAI::elevationFor(1000.0f, 0.0f, 10.0f, 50.0f), "Out of reach is no elevation at all");

    using namespace OpponentAI;
    // Aim: better with difficulty, with accuracy crates, and with each shot at the same place.
    {
        require(aimSpread(kEasy, 0, 0) > aimSpread(kMedium, 0, 0) && aimSpread(kMedium, 0, 0) > aimSpread(kHard, 0, 0),
                "Each level aims better than the one below");
        require(std::abs(aimSpread(kMedium, 0, 0) - glm::radians(kMedium.spreadDegrees)) < 1e-6f, "The first shot has the level's own spread");
        require(aimSpread(kMedium, 1, 0) < aimSpread(kMedium, 0, 0), "Accuracy crates help");
        for (int shot = 0; shot < 2; ++shot)
            require(aimSpread(kMedium, 0, shot + 1) < aimSpread(kMedium, 0, shot), "Staying put gets you hit");
        require(aimSpread(kEasy, 0, 50) > 0 && aimSpread(kEasy, 0, 50) == aimSpread(kEasy, 0, 60), "But it never becomes perfect");
    }
    // What a shot is worth, allowing for missing.
    {
        const float spread = aimSpread(kMedium, 0, 0);
        require(gunWorth(1, 0, 90) == 1 && gunWorth(1, spread, 90) < gunWorth(1, spread, 30), "Closer is easier to hit from");
        require(gunWorth(1.5f, spread, 50) > gunWorth(1, spread, 50), "A shot at the rear beats one at the side");
        auto mortar = [&](float distance, float error) { return mortarWorth(Mortar::kDamage, error, Mortar::scatter(distance, 0, false), distance); };
        require(mortar(100, spread) < mortar(30, spread) && mortar(60, aimSpread(kEasy, 0, 0)) < mortar(60, 0), "The mortar likewise");
        require(mortar(60, 0) < gunWorth(1, 0, 60), "Nobody lobs a shell at a side the gun can hit");
    }
    // Where to fire from.
    {
        auto score = [&](Spot spot, const Difficulty& level = kMedium, bool seen = true) { return scoreSpot(spot, level, seen); };
        const Spot plain{.drive = 10, .targetDistance = 50, .shotWorth = 1};
        auto with = [&](auto change) { Spot spot = plain; change(spot); return spot; };
        require(score(plain) > score(with([](Spot& s) { s.shotWorth = 0; })), "Somewhere with a shot beats somewhere without");
        require(score(with([](Spot& s) { s.shotWorth = 1.5f; })) > score(plain), "A shot at the rear beats one at the side");
        require(score(with([](Spot& s) { s.targetDistance = 25; })) > score(plain), "Closer is easier to hit from");
        require(score(with([](Spot& s) { s.drive = 30; })) < score(plain), "Driving further costs fuel");
        const Spot hidden = with([](Spot& s) { s.hidden = true; });
        require(score(hidden) > score(plain) && score(hidden, kEasy) == score(plain, kEasy), "Cover counts, except to Easy");
        require(score(plain, kMedium, false) > score(hidden, kMedium, false), "With its target lost, a view of the place is worth more");
        // Crates: worth a detour, less so further away, and it goes on from there if it can.
        const float best = 1.2f;
        require(scoreCrate(PowerUpType::ExtraShell, 0, best, 8, 25) > best, "An extra shell close by is worth fetching first");
        require(scoreCrate(PowerUpType::ExtraShell, 0, best, 8, 5) < scoreCrate(PowerUpType::ExtraShell, 0, best, 8, 25),
                "Less so when that leaves it stranded without a shot");
        require(scoreCrate(PowerUpType::IncreasedDamage, 0, best, 30, 25) < scoreCrate(PowerUpType::IncreasedDamage, 0, best, 5, 25),
                "Or when it is far");
        require(scoreCrate(PowerUpType::AimAssist, 1, best, 1, 25) < 0, "It never fetches one it cannot use");
    }
    // Names and numbers on the command line.
    {
        for (const Difficulty& level : {kEasy, kMedium, kHard}) {
            std::string name = level.name;
            for (char& c : name) c = char(std::tolower(c));
            const auto parsed = parseDifficulty(name.c_str());
            require(parsed && parsed->spreadDegrees == level.spreadDegrees && parsed->takesCover == level.takesCover, "Levels parse by name");
        }
        const auto number = parseDifficulty("2.5");
        require(number && number->spreadDegrees == 2.5f && !*number->name, "A number is a spread, and no named level");
        for (const char* bad : {"-1", "90", "insane", "3x", ""}) require(!parseDifficulty(bad), "Anything else is rejected");
    }
}
