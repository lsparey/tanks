#pragma once

#include <algorithm>
#include <cmath>

#include <glm/glm.hpp>

// How much faster a track runs than the ground goes by under it, when the tank is asked
// for more than it can grip. Presentation only: it never moves the tank, which handles
// just as it would without it.
namespace TrackSlip {
struct Situation {
    float demand = 0;    // of this track, -1 to 1
    float speed = 0;     // forwards
    float topSpeed = 1;  // in the way it is asked to go
    float rise = 0;      // sine of the slope ahead of the bow
    bool blocked = false;
    float wade = 0;      // 0 dry to 1 as deep as it can go
};
constexpr float kFastest = 3.2f;

// Nothing on firm ground gentler than about 24 degrees, however hard it pulls away.
inline float speed(const Situation& s) {
    const float way = s.demand < 0 ? -1.0f : 1.0f;
    const float struggle = std::max({glm::smoothstep(0.40f, 0.60f, s.rise * way), s.blocked ? 1.0f : 0.0f, 0.35f * s.wade});
    const float spare = 1.0f - glm::clamp(s.speed * way / s.topSpeed, 0.0f, 1.0f);
    return s.demand * kFastest * struggle * spare;
}
// It takes hold and lets go over a moment.
inline float follow(float now, float target, float dt) { return now + (target - now) * (1.0f - std::exp(-7.0f * dt)); }
}  // namespace TrackSlip
