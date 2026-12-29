#pragma once

#include <cmath>
#include <glm/glm.hpp>

// The breeze, shared by trees, smoke and dust. grass.vert and basic.frag's
// kCloudDrift blow the same way.
namespace Wind {
// Every rate is a whole number of turns in 128 s, which the wind's clock wraps on.
constexpr float kTurn = 6.28318530718f / 128.f;
constexpr float kMeanSway = .007f;

// How far a tree leans at this place and moment: a steady lean with gusts on top.
inline glm::vec2 sway(glm::vec2 place, float seconds) {
    float phase = glm::dot(place, glm::vec2(.08f,.05f));
    float along = kMeanSway + .009f * std::sin(seconds*kTurn*13.f+phase)
                            + .003f * std::sin(seconds*kTurn*5.f+phase*1.7f);
    float across = .004f * std::sin(seconds*kTurn*17.f+phase+1.2f);
    return glm::vec2(.8f,.6f)*along + glm::vec2(-.6f,.8f)*across;
}

// Speed of the air near the ground, in m/s. It rises and falls with the trees'
// gusts, but only part of the way, so smoke never turns back into the wind.
constexpr float kMeanSpeed = .335f;
inline glm::vec2 speed(glm::vec2 place, float seconds) {
    return kMeanSpeed * glm::mix(glm::vec2(.8f,.6f), sway(place, seconds) / kMeanSway, .4f);
}
} // namespace Wind
