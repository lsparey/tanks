#pragma once

#include <optional>
#include <span>

#include <glm/glm.hpp>

#include "PowerUp.h"

// Pure, deterministic opponent decision-making (see PLAN.md's "Opponent
// AI"). No Tank/Vulkan dependency, by design -- Tank needs a live Vulkan
// context to construct at all, so anything meant to be unit-tested
// headlessly has to work with plain positions/distances instead, the same
// split MatchState/Projectile already use. Application is the only thing
// that reads live Tank/MatchState data and turns these decisions into
// per-frame Tank::Controls. PowerUp.h is a lightweight pure-enum header
// (see its own comment), so pulling it in here doesn't compromise that.
namespace OpponentAI {

// One opponent difficulty tier. `aimSkill` feeds aimErrorRadians (higher
// is less error). `tactical` switches driveTankWithAI from the plain fixed
// 3-degree, analytically-powered shot to Hard's planned one: it simulates
// candidate (elevation, aim point) shots against the real terrain, trees,
// rocks, crates and front armor before committing (so it lobs over cover
// and onto the side/rear deck instead of splashing short or into a front
// plate), converges its turret/elevation/power to the nearest control step
// rather than a loose tolerance, re-checks the exact shot before firing,
// turns its own hull to face the player before ending its turn (front
// armor), and ignores crates that do nothing for an AI (AimAssist,
// TighterAccuracy).
struct Difficulty {
    float aimSkill = 1000.0f;
    bool tactical = false;
};
// Easy is the original Medium (6 degrees of yaw error) and Medium the
// original Hard (aim error ~0.006 degrees, i.e. none -- see fireProjectile's
// comment on why the opponent also skips generic shot dispersion).
inline constexpr Difficulty kEasy{1.0f, false};
inline constexpr Difficulty kMedium{1000.0f, false};
inline constexpr Difficulty kHard{1000.0f, true};

// "easy"/"medium"/"hard", or a bare positive number as a non-tactical
// aimSkill (the old --ai-difficulty form). Nullopt on anything else.
std::optional<Difficulty> parseDifficulty(const char* text);

// Tolerance for a bang-bang (held key) control that moves `ratePerSecond`
// per second: just over half of one frame's step, so the axis stops on
// whichever step lands nearest the target instead of the first one inside
// a loose window (a fixed 0.02 power window was worth several meters of
// range at typical engagement distances). Floored so a very short frame
// can't make the window impossibly tight.
float nearestStepTolerance(float ratePerSecond, float deltaTime, float floor);

// Move-phase target: the nearest alive crate within `seekRadius` if any
// (PLAN.md's "reaching the nearest reachable crate"); otherwise a point
// `engagementRange` from the player's current position along the
// opponent-to-player line, closing distance -- or the opponent's own
// current position (hold, meaning "don't move") if already within
// `engagementRange` ("keeping line of fire": read here as not driving
// past a sensible engagement distance, not a line-of-sight raycast).
// Deliberately dead-ahead, not randomized off that line -- this function
// has no obstacle/tree awareness, so any deviation risks aiming the
// straight-line drive at wooded ground instead of the terrain the level's
// route was actually placed clear of.
//
// `crateTypes`, if given (parallel to `aliveCrates`, same length), lets the
// nearest-crate search skip a `MoreFuel` crate once `selfFuelFraction`
// (fuel already held, as a 0..1 fraction of capacity) is above
// `kFuelSkipThreshold`, so the AI doesn't detour for fuel it doesn't need
// while a more impactful crate might be reachable instead. An empty span
// (the default) disables this and falls back to pure nearest-distance,
// matching the original behavior exactly.
//
// `ignoreAimCrates` also skips AimAssist/TighterAccuracy crates -- neither
// does anything for an AI whose aim error is already ~0 (Hard).
//
// A crate within `opponentClearance` of the player is skipped entirely
// (never targeted), even if it's the nearest one -- this function has no
// obstacle avoidance, so a straight line to a crate sitting right next to
// the player is a straight line into the player's own hull, which the
// collision system then blocks; without this, the AI can get wedged
// against the player, triggering repeated stuck-recovery and eventually
// firing from point-blank range, where tiny position noise swings the
// bearing wildly and even a perfect solver looks like it's aiming wrong.
glm::vec2 chooseMoveTarget(glm::vec2 myPosition, glm::vec2 playerPosition,
                            std::span<const glm::vec2> aliveCrates,
                            float seekRadius = 45.0f, float engagementRange = 40.0f,
                            std::span<const PowerUpType> crateTypes = {},
                            float selfFuelFraction = 0.0f, float opponentClearance = 8.0f,
                            bool ignoreAimCrates = false);

// Ballistic solve for a shot fired at a fixed `elevationRadians` -- this
// game's design commits range to shot power, not elevation (this AI never
// aims elevation as a second axis; see kAiElevationTarget's own comment in
// driveTankWithAI), so this solves only power, but it must solve for the
// speed that actually lands at horizontalDistance *at that elevation*, not
// a horizontal (elevation 0) launch: this game's weak gravity (see
// Projectile::kGravity) makes even a few degrees of elevation add a large
// amount of hang time and therefore range, so treating a non-level shot as
// level was a real, large, systematic overshoot, not a rounding error.
// Derived from the same closed-form projectile-range algebra
// tests/ProjectileTest.cpp's landingDistance() integrates numerically:
// x = v*cos(e)*t, 0 = dropHeight + v*sin(e)*t - 0.5*g*t^2; substituting
// t = x / (v*cos(e)) and solving for v gives the formula this implements.
// `dropHeight` is the muzzle's height above the target's own elevation (may
// be negative for an uphill target, as long as `elevationRadians` alone can
// still cover it). Returns a shot-power fraction in [0, 1] -- clamped, not
// extrapolated, so a target outside the reachable range gets the nearest
// achievable power rather than an impossible one; also clamped to maximum
// power when the fixed elevation can never reach a target sitting too far
// above the muzzle for any speed to compensate.
float solvePowerForDistance(float horizontalDistance, float dropHeight, float elevationRadians, float gravity,
                            float minShotSpeed, float maxShotSpeed);

// Deliberate aim error in radians: shrinks as `difficulty` increases (1.0
// is the default) and as `accuracyBonus` (the same CombatantState field
// TighterAccuracy raises for the player's own dispersion, see
// MatchState::dispersionDegrees) increases. Floored at zero.
float aimErrorRadians(float difficulty, float accuracyBonus);

}  // namespace OpponentAI
