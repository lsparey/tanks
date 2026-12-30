#include "scene/Mortar.h"
#include "scene/OpponentAI.h"
#include "scene/Projectile.h"
#include "scene/Routes.h"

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
        auto mortar = [&](float distance, float error) { return mortarWorth(Mortar::kDamage, error, Mortar::scatter(distance, 0), distance); };
        require(mortar(100, spread) < mortar(30, spread) && mortar(60, aimSpread(kEasy, 0, 0)) < mortar(60, 0), "The mortar likewise");
        require(mortar(60, 0) <= gunWorth(1.5f, 0, 60), "It is worth no more than the gun does to the rear");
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
        require(scoreCrate(PowerUpType::Mortar, 0, best, 8, 25) > best, "Likewise a mortar");
    }
    // Finding a way round: a wall with a gap at one end, and a pen with no way out.
    {
        auto blocked = [](glm::vec2 p) { return std::abs(p.y - 6) < 1.5f && p.x < 8; };
        auto clear = [&](glm::vec2 a, glm::vec2 b) {
            for (int i = 0; i <= 100; ++i) if (blocked(glm::mix(a, b, i / 100.0f))) return false;
            return true;
        };
        auto stand = [&](glm::vec2 p) { return !blocked(p); };
        const Routes routes({0, 0}, 40, clear, stand);
        const auto round = routes.toward({0, 12}, 3, clear);
        require(!round.points.empty() && round.points.back() == glm::vec2(0, 12), "There is a way round the wall");
        require(round.length > 18 && round.length < 30, "And not a silly one");
        glm::vec2 at(0, 0);
        for (glm::vec2 next : round.points) { require(clear(at, next), "Every leg is clear"); at = next; }
        int straight = 0, all = 0;
        routes.each(3, [&](glm::vec2 end, const Routes::Route& route) {
            ++all;
            straight += route.points.size() == 1;
            glm::vec2 before(0, 0);
            for (glm::vec2 next : route.points) { require(clear(before, next) && stand(next), "No route goes through anything"); before = next; }
            require(route.length <= 40.01f && route.length >= glm::length(end) - 0.01f, "Routes are as long as they are");
        });
        require(all > 30 && straight < all, "It reaches places it cannot drive straight to");
        // Too close to the edge to stand for the first few metres.
        const Routes tight({0, 0}, 40, [](glm::vec2, glm::vec2) { return true; }, [](glm::vec2 p) { return p.x > 4; });
        require(!tight.toward({20, 0}, 3, [](glm::vec2, glm::vec2) { return true; }).points.empty(), "It can leave a tight spot");
        const Routes pen({0, 0}, 40, [](glm::vec2, glm::vec2) { return true; }, [](glm::vec2 p) { return glm::length(p) < 5; });
        require(pen.toward({20, 0}, 3, [](glm::vec2, glm::vec2) { return true; }).points.empty(), "No way out is no way out");
    }
    // What to take after holding ground: the mortar to reach a hidden target, then to hit harder.
    {
        std::array<int, kPowerUpTypeCount> held{};
        require(chooseSupply(held, false, false) == PowerUpType::Mortar, "A hidden target wants the mortar");
        require(chooseSupply(held, false, true) == PowerUpType::ExtraShell, "One in view, another shot");
        require(chooseSupply(held, true, false) == PowerUpType::IncreasedDamage, "With a mortar, something to go with it");
        held[static_cast<size_t>(PowerUpType::IncreasedDamage)] = 1;
        require(chooseSupply(held, true, false) == PowerUpType::ExtraShell, "With both, another shot");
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
