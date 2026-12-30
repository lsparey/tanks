#pragma once

#include <algorithm>

#include <glm/glm.hpp>

// What a shell bursting at a point does to a tank: how much of its health goes, and
// whether its tracks are damaged. A tank here is only its outline, so the opponent
// can work out shots at where it believes a tank is, not where one really is.
namespace ArmourHit {

struct Hull {
    glm::vec3 position{0};  // middle, on the ground
    glm::vec2 axis{0, 1};   // the way it faces, seen from above
    float halfSegmentLength = 0, radius = 1, height = 1;  // a capsule, seen from above
    float length() const { return 2 * (halfSegmentLength + radius); }
};
enum class Zone { Front, Side, Rear, Top };  // Top: a mortar shell, from anywhere
struct Hit { Zone zone = Zone::Side; float damage = 0; bool direct = false, tracks = false; };

// Health lost by a full hit: the front armour is thickest, the engine deck thinnest.
// A tank has 3 (MatchState::kMaxHealth), so two hits in the rear destroy it.
inline float damageAt(Zone zone) { return zone == Zone::Front ? .5f : zone == Zone::Side ? 1.f : 1.5f; }
// No shell of the gun's destroys an undamaged tank, even in the rear with More Damage. The
// mortar can: it takes two crates together and a direct hit, which an accuracy crate all but ensures.
inline constexpr float kMostDamage = 2.5f;
// Within 60 degrees of straight ahead is the front; the rear is narrower, 40.
inline constexpr float kFrontCosine = .5f, kRearCosine = .766f;
// The tracks are the lower part of the side.
inline constexpr float kTrackHeight = .5f;

inline float distance(const Hull& hull, glm::vec2 point) {
    const glm::vec2 middle(hull.position.x, hull.position.z);
    const float along = glm::clamp(glm::dot(point - middle, hull.axis), -hull.halfSegmentLength, hull.halfSegmentLength);
    return std::max(0.f, glm::length(point - middle - hull.axis * along) - hull.radius);
}

// Damage falls away evenly to nothing at splashRadius from the hull. Only a direct hit
// can damage the tracks.
inline Hit assess(const Hull& hull, glm::vec3 point, float splashRadius, float damageMultiplier) {
    Hit hit;
    const glm::vec2 at(point.x, point.z), out = at - glm::vec2(hull.position.x, hull.position.z);
    const float away = distance(hull, at), size = glm::length(out);
    const float ahead = size > 1e-4f ? glm::dot(out / size, hull.axis) : 0.f;
    hit.zone = ahead >= kFrontCosine ? Zone::Front : ahead <= -kRearCosine ? Zone::Rear : Zone::Side;
    hit.damage = std::min(kMostDamage, std::max(0.f, 1 - away / splashRadius) * damageMultiplier * damageAt(hit.zone));
    hit.direct = away <= .05f;
    hit.tracks = hit.direct && hit.zone == Zone::Side && point.y <= hull.position.y + kTrackHeight * hull.height;
    return hit;
}

// A mortar shell comes down on the roof, where the armour is the same all over.
inline Hit assessMortar(const Hull& hull, glm::vec3 point, float blastRadius, float fullDamage) {
    Hit hit;
    const float away = distance(hull, {point.x, point.z});
    hit.zone = Zone::Top;
    hit.direct = away <= .05f;
    hit.damage = (hit.direct ? 1.f : std::max(0.f, 1 - away / blastRadius)) * fullDamage;
    return hit;
}

}  // namespace ArmourHit
