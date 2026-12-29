#pragma once

#include <algorithm>
#include <cmath>

#include <glm/glm.hpp>

#include "Projectile.h"

// The mortar on the turret roof: the shot for a target the gun has no line to. It is aimed
// at a place on the ground, from above, and always goes off at the same steep angle; only
// its speed decides how far. It lands somewhere within scatter() of where it was aimed.
namespace Mortar {

inline constexpr float kElevation = 1.1344640f;  // 65 degrees
// Far heavier than the gun's shells: it has to go up and come down while people watch.
inline constexpr float kGravity = 35.0f;
inline constexpr float kNearest = 18.0f;    // no closer than this, or it lands on its own tank
inline constexpr float kBlastRadius = 4.5f;
// A full hit, wherever it lands: a fifth of a tank's health, little more than
// the gun does to the front. It is for when there is no better shot.
inline constexpr float kDamage = 0.6f;

// Metres either way. Accuracy crates and aim assist close it up.
inline float scatter(float distance, float accuracyBonus, bool assisted) {
    return (2.0f + 0.04f * distance) / (1.0f + std::max(0.0f, accuracyBonus)) * (assisted ? 0.5f : 1.0f);
}

inline Projectile launch(glm::vec3 from, glm::vec3 to) {
    const glm::vec2 over(to.x - from.x, to.z - from.z);
    const float distance = std::max(glm::length(over), 0.1f), cosine = std::cos(kElevation), sine = std::sin(kElevation);
    // Where the straight line at this angle would pass over the target, and so how far to fall.
    const float fall = std::max(distance * sine / cosine - (to.y - from.y), 0.1f * distance);
    const float speed = distance / cosine * std::sqrt(kGravity / (2.0f * fall));
    Projectile shell;
    shell.position = shell.previousPosition = from;
    shell.velocity = glm::vec3(over.x / distance * cosine, sine, over.y / distance * cosine) * speed;
    shell.gravity = kGravity;
    shell.lifetimeRemaining = 12.0f;
    shell.mortar = true;
    return shell;
}

inline float flightSeconds(glm::vec3 from, glm::vec3 to) {
    const Projectile shell = launch(from, to);
    const float across = glm::length(glm::vec2(shell.velocity.x, shell.velocity.z));
    return glm::length(glm::vec2(to.x - from.x, to.z - from.z)) / across;
}

}  // namespace Mortar
