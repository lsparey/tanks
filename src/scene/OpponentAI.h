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

// Every level plans its shots around hills, trees and rocks, chooses where to fire from,
// and acts only on what it has seen (see Sighting). They differ in how well.
struct Difficulty {
    const char* name = "";         // as on the start menu; empty for a level given as a number
    float spreadDegrees = 2.5f;    // the most its first shot at a place is out by, either side
    float misjudgement = 0.0f;     // how far off its opinion of a firing position can be
    bool takesCover = true;        // values being out of sight, and drives there after firing
    bool searches = true;          // works out where you may have gone, not only where you were
};
inline constexpr Difficulty kEasy{"EASY", 6.5f, 0.5f, false, false};
inline constexpr Difficulty kMedium{"MEDIUM", 2.2f, 0.2f, true, true};
inline constexpr Difficulty kHard{"HARD", 0.5f, 0.0f, true, true};

// "easy"/"medium"/"hard", or a bare number: Medium with that many degrees of spread.
// Nullopt on anything else.
std::optional<Difficulty> parseDifficulty(const char* text);

// Aim error in radians, the most either way. Smaller with each shot fired at the same
// place, as a gunner corrects from where the last one fell, so it pays not to stay put;
// and with the accuracy crates it has collected (MatchState's accuracyBonus).
float aimSpread(const Difficulty& difficulty, float accuracyBonus, int shotsAtSamePlace);

// Somewhere it could drive to and fire from.
struct Spot {
    float drive = 0.0f;            // metres
    float targetDistance = 0.0f;   // from there
    float shotDamage = 0.0f;       // of the best shot from there, perfectly aimed
    bool hidden = false;           // from where it believes the target is
};
// How good it is, about in units of a full hit. targetSeen: whether it can see its target
// now; if not, somewhere with a view of where it last was is worth more.
float scoreSpot(const Spot& spot, const Difficulty& difficulty, float spreadRadians, bool targetSeen);
// How good it is to fetch a crate first, on the same scale. Afterwards it can fire from there,
// or if it still has fuel, go on to somewhere about as good as the best spot it knows.
float scoreCrate(PowerUpType crate, float scoreThere, float bestSpot, float drive, float fuelAfterwards);

// Ballistic solve for a shot fired at a fixed `elevationRadians` -- this
// game's design commits range to shot power, not elevation (the
// opponent tries several elevations, see planTacticalShot), so this solves only power, but it must solve for the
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

}  // namespace OpponentAI
