#include "scene/OpponentAI.h"
#include "scene/Projectile.h"

#include <cmath>
#include <stdexcept>
#include <vector>

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

bool close(glm::vec2 a, glm::vec2 b) { return glm::length(a - b) < 1e-4f; }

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
    // chooseMoveTarget: no crates, far from the player -> close distance to
    // exactly engagementRange along the opponent-to-player line.
    {
        glm::vec2 target = OpponentAI::chooseMoveTarget({0, 0}, {100, 0}, {}, 45.0f, 40.0f);
        require(close(target, {60, 0}), "Closes distance to exactly engagementRange from the player");
    }
    // Already within engagementRange, no crates -> hold (target == self).
    {
        glm::vec2 target = OpponentAI::chooseMoveTarget({0, 0}, {30, 0}, {}, 45.0f, 40.0f);
        require(close(target, {0, 0}), "Holds position once already within engagementRange");
    }
    // A crate within seekRadius takes priority over closing distance, even
    // though the player is far away.
    {
        std::vector<glm::vec2> crates = {{10, 0}, {-5, 5}};
        glm::vec2 target = OpponentAI::chooseMoveTarget({0, 0}, {200, 0}, crates, 45.0f, 40.0f);
        require(close(target, {-5, 5}), "Nearest in-range crate is prioritized over closing distance");
    }
    // A crate exists but is outside seekRadius -- ignored, falls back to
    // closing distance toward the player instead.
    {
        std::vector<glm::vec2> crates = {{100, 100}};
        glm::vec2 target = OpponentAI::chooseMoveTarget({0, 0}, {50, 0}, crates, 20.0f, 40.0f);
        require(close(target, {10, 0}), "Out-of-range crate is ignored, falls back to closing distance");
    }
    // A crate sitting too close to the player is skipped entirely, even
    // though it's the nearest one -- approaching it would mean driving into
    // the player's own collision footprint. Falls back to the farther,
    // clear crate instead.
    {
        std::vector<glm::vec2> crates = {{5, 0}, {-8, 0}};
        glm::vec2 target = OpponentAI::chooseMoveTarget({0, 0}, {6, 0}, crates, 45.0f, 40.0f, {}, 0.0f, 8.0f);
        require(close(target, {-8, 0}), "A crate too close to the player is skipped for a farther, clear one");
    }
    // ...but still sought once it's far enough from the player, or when
    // opponentClearance is small enough not to exclude it.
    {
        std::vector<glm::vec2> crates = {{5, 0}, {-8, 0}};
        glm::vec2 target = OpponentAI::chooseMoveTarget({0, 0}, {6, 0}, crates, 45.0f, 40.0f, {}, 0.0f, 0.5f);
        require(close(target, {5, 0}), "A crate near the player is still sought once clearance allows it");
    }
    // Fuel-aware crate skip: a MoreFuel crate is skipped once selfFuelFraction
    // is above threshold, when crate types are provided, leaving a farther
    // non-fuel crate as the target instead.
    {
        std::vector<glm::vec2> crates = {{10, 0}, {20, 0}};
        std::vector<PowerUpType> types = {PowerUpType::MoreFuel, PowerUpType::IncreasedDamage};
        glm::vec2 target = OpponentAI::chooseMoveTarget({0, 0}, {200, 0}, crates, 45.0f, 40.0f, types, 0.8f);
        require(close(target, {20, 0}), "A MoreFuel crate is skipped when fuel is already plentiful");
    }
    // ...but still sought when fuel is low.
    {
        std::vector<glm::vec2> crates = {{10, 0}, {20, 0}};
        std::vector<PowerUpType> types = {PowerUpType::MoreFuel, PowerUpType::IncreasedDamage};
        glm::vec2 target = OpponentAI::chooseMoveTarget({0, 0}, {200, 0}, crates, 45.0f, 40.0f, types, 0.2f);
        require(close(target, {10, 0}), "A MoreFuel crate is still sought when fuel is low");
    }
    // ...and sought regardless of fuel when no crate types are given (the
    // default), matching the original nearest-distance-only behavior.
    {
        std::vector<glm::vec2> crates = {{10, 0}, {20, 0}};
        glm::vec2 target = OpponentAI::chooseMoveTarget({0, 0}, {200, 0}, crates, 45.0f, 40.0f, {}, 0.8f);
        require(close(target, {10, 0}), "Without crate types, the nearest crate is always chosen");
    }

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
    // At a fixed non-level elevation (the AI's actual fired elevation --
    // see kAiElevationTarget), the solved speed must still land at
    // (approximately) the requested horizontal distance -- this is the
    // exact bug that made Hard-mode shots sail over the player: solving as
    // if elevation were 0 while actually firing a few degrees up. Distances
    // are chosen to keep the required speed inside [kMinSpeed, kMaxSpeed]
    // (unclamped) for every dropHeight, so this isolates the algebra from
    // the separate, expected min/max-power clamping tested above.
    {
        constexpr float kElevation = 0.0523599f;  // ~3 degrees, matches kAiElevationTarget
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

    // aimErrorRadians: shrinks with difficulty and accuracyBonus, floored at zero.
    {
        float baseline = OpponentAI::aimErrorRadians(1.0f, 0.0f);
        require(baseline > 0.0f, "Default difficulty/accuracy still has some aim error");
        require(OpponentAI::aimErrorRadians(2.0f, 0.0f) < baseline, "Higher difficulty shrinks aim error");
        require(OpponentAI::aimErrorRadians(1.0f, 1.0f) < baseline, "Collected accuracy bonus shrinks aim error");
        require(OpponentAI::aimErrorRadians(1.0f, 100.0f) == 0.0f, "Aim error cannot go negative");
    }

    // Hard skips crates that do nothing for a zero-aim-error AI, falling
    // back to the next useful one; other tiers still take the nearest.
    {
        std::vector<glm::vec2> crates = {{5, 0}, {8, 0}, {12, 0}};
        std::vector<PowerUpType> types = {PowerUpType::AimAssist, PowerUpType::TighterAccuracy,
                                          PowerUpType::IncreasedDamage};
        glm::vec2 hard = OpponentAI::chooseMoveTarget({0, 0}, {200, 0}, crates, 45.0f, 40.0f, types, 0.0f, 8.0f, true);
        require(close(hard, {12, 0}), "ignoreAimCrates skips AimAssist/TighterAccuracy crates");
        glm::vec2 other = OpponentAI::chooseMoveTarget({0, 0}, {200, 0}, crates, 45.0f, 40.0f, types, 0.0f, 8.0f, false);
        require(close(other, {5, 0}), "Without ignoreAimCrates the nearest crate is still chosen");
    }

    // Difficulty tiers: each is strictly harder than the one below, and the
    // CLI names/numbers parse to them.
    {
        require(OpponentAI::aimErrorRadians(OpponentAI::kEasy.aimSkill, 0.0f) >
                    OpponentAI::aimErrorRadians(OpponentAI::kMedium.aimSkill, 0.0f),
                "Easy has more aim error than Medium");
        require(!OpponentAI::kMedium.tactical && OpponentAI::kHard.tactical, "Only Hard plans tactically");
        require(OpponentAI::kHard.aimSkill >= OpponentAI::kMedium.aimSkill, "Hard aims at least as well as Medium");
        auto hard = OpponentAI::parseDifficulty("hard");
        require(hard && hard->tactical, "\"hard\" parses to the tactical tier");
        auto easy = OpponentAI::parseDifficulty("easy");
        require(easy && !easy->tactical && easy->aimSkill == OpponentAI::kEasy.aimSkill, "\"easy\" parses to Easy");
        auto numeric = OpponentAI::parseDifficulty("2.5");
        require(numeric && numeric->aimSkill == 2.5f && !numeric->tactical, "A bare number is a non-tactical aim skill");
        require(!OpponentAI::parseDifficulty("0"), "Zero aim skill is rejected");
        require(!OpponentAI::parseDifficulty("-1"), "Negative aim skill is rejected");
        require(!OpponentAI::parseDifficulty("insane"), "Unknown names are rejected");
        require(!OpponentAI::parseDifficulty("3x"), "Trailing junk is rejected");
    }

    // nearestStepTolerance: just over half a frame's step, so a bang-bang
    // axis always has a step landing inside the window; floored.
    {
        float step = 0.5f * (1.0f / 60.0f);
        float tolerance = OpponentAI::nearestStepTolerance(0.5f, 1.0f / 60.0f, 0.0f);
        require(tolerance > 0.5f * step && tolerance < step, "Tolerance is between half and one full step");
        require(OpponentAI::nearestStepTolerance(0.5f, 1e-6f, 0.002f) == 0.002f, "Tolerance is floored");
    }
}
