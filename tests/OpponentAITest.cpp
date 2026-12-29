#include "scene/OpponentAI.h"
#include "scene/Projectile.h"

#include <cctype>
#include <cmath>
#include <stdexcept>
#include <string>

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

// Independently verifies solvePowerForDistance's closed-form algebra by
// numerically integrating the same ballistic motion Projectile uses (see
// tests/ProjectileTest.cpp's own landingDistance()), rather than
// re-deriving the same formula a second time -- that would just duplicate
// whatever bug the derivation had, not catch it.
float landingDistance(float speed, float dropHeight, float elevationRadians) {
    Projectile shell;
    shell.position = {0.0f, dropHeight, 0.0f};
    shell.previousPosition = shell.position;
    shell.velocity = {0.0f, speed * std::sin(elevationRadians), speed * std::cos(elevationRadians)};
    shell.lifetimeRemaining = 1e6f;
    constexpr float kStep = 1.0f / 240.0f;
    float simulated = 0.0f;
    while (shell.position.y > 0.0f) {
        shell.update(kStep);
        simulated += kStep;
        if (simulated > 300.0f) throw std::runtime_error("shell did not land within a bounded simulation window");
    }
    float t = shell.previousPosition.y / (shell.previousPosition.y - shell.position.y);
    glm::vec3 landing = glm::mix(shell.previousPosition, shell.position, t);
    return glm::length(glm::vec2(landing.x, landing.z));
}

int main() {
    // solvePowerForDistance: monotonic in distance, clamped at both ends --
    // mirrors item 4's own landing-distance monotonicity tests. Elevation
    // 0 exactly reproduces the original level-shot algebra.
    {
        constexpr float kDropHeight = 1.5f, kElevation = 0.0f, kGravity = Projectile::kGravity, kMinSpeed = 4.5f * Projectile::kPace, kMaxSpeed = 45.0f * Projectile::kPace;
        float previous = -1.0f;
        for (float distance : {5.0f, 20.0f, 50.0f, 90.0f, 140.0f}) {
            float power = OpponentAI::solvePowerForDistance(distance, kDropHeight, kElevation, kGravity, kMinSpeed, kMaxSpeed);
            require(power >= 0.0f && power <= 1.0f, "Solved power stays within [0, 1]");
            require(power > previous, "Solved power is strictly monotonic in distance");
            previous = power;
        }
        require(OpponentAI::solvePowerForDistance(0.0f, kDropHeight, kElevation, kGravity, kMinSpeed, kMaxSpeed) == 0.0f,
                "A target at zero distance clamps to minimum power");
        require(OpponentAI::solvePowerForDistance(10000.0f, kDropHeight, kElevation, kGravity, kMinSpeed, kMaxSpeed) == 1.0f,
                "A target far beyond the reachable range clamps to maximum power");
    }
    // At a fixed non-level elevation, the solved speed must still land at
    // (approximately) the requested horizontal distance -- this is the
    // exact bug that once made shots sail over the player: solving as
    // if elevation were 0 while actually firing a few degrees up. Distances
    // are chosen to keep the required speed inside [kMinSpeed, kMaxSpeed]
    // (unclamped) for every dropHeight, so this isolates the algebra from
    // the separate, expected min/max-power clamping tested above.
    {
        constexpr float kElevation = 0.0523599f;  // 3 degrees
        constexpr float kGravity = Projectile::kGravity, kMinSpeed = 4.5f * Projectile::kPace, kMaxSpeed = 45.0f * Projectile::kPace;
        auto checkLands = [&](float dropHeight, float distance) {
            float power = OpponentAI::solvePowerForDistance(distance, dropHeight, kElevation, kGravity, kMinSpeed, kMaxSpeed);
            float speed = kMinSpeed + power * (kMaxSpeed - kMinSpeed);
            float actual = landingDistance(speed, dropHeight, kElevation);
            require(std::abs(actual - distance) < 0.5f,
                    "Solved power lands within half a unit of the requested distance at a fixed elevation");
        };
        for (float dropHeight : {1.5f, 3.0f}) {
            for (float distance : {30.0f, 50.0f, 80.0f}) checkLands(dropHeight, distance);
        }
        for (float distance : {50.0f, 80.0f}) checkLands(6.0f, distance);
    }
    // A target sitting too far above the muzzle for the fixed upward
    // elevation alone to ever reach clamps to maximum power rather than
    // computing a nonsensical (negative/NaN) required speed.
    {
        float power = OpponentAI::solvePowerForDistance(5.0f, -100.0f, 0.0523599f, Projectile::kGravity, 4.5f, 45.0f);
        require(power == 1.0f, "An unreachably elevated target clamps to maximum power");
    }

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
    // Where to fire from.
    {
        const float spread = aimSpread(kMedium, 0, 0);
        auto score = [&](Spot spot, const Difficulty& level = kMedium, bool seen = true) { return scoreSpot(spot, level, spread, seen); };
        const Spot plain{.drive = 10, .targetDistance = 50, .shotDamage = 1};
        auto with = [&](auto change) { Spot spot = plain; change(spot); return spot; };
        require(score(plain) > score(with([](Spot& s) { s.shotDamage = 0; })), "Somewhere with a shot beats somewhere without");
        require(score(with([](Spot& s) { s.shotDamage = 1.5f; })) > score(plain), "A shot at the rear beats one at the side");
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
