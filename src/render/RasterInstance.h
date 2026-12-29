#pragma once

#include <cmath>
#include <cstddef>
#include <glm/glm.hpp>

#include "../scene/Wind.h"

// std430 layout shared with basic.vert. Wind is evaluated once per placement,
// then copied to any bark/foliage batches that reference that placement.
struct RasterInstance {
    glm::mat4 model{1};
    // Last frame's model matrix, for the motion-vector buffer (see basic.vert/
    // frag). Static placements (trees, shrubs) pass the same matrix for both
    // -- only wind bending moves them, already carried separately via wind/
    // previousWind below.
    glm::mat4 previousModel{1};
    // xyz: bend; w: how far leaves flutter, in model units (see tree_wind.glsl).
    glm::vec4 wind{0};
    glm::vec4 previousWind{0};
    // x: fine coverage; y: 1 where leaves are single sheets (the near level),
    // rising to 2 close up;
    // z: stable group seed; w: history reactivity.
    glm::vec4 foliageFade{0};
};
static_assert(offsetof(RasterInstance, previousModel) == 64);
static_assert(offsetof(RasterInstance, wind) == 128);
static_assert(offsetof(RasterInstance, previousWind) == 144);
static_assert(offsetof(RasterInstance, foliageFade) == 160);
static_assert(sizeof(RasterInstance) == 176);

inline glm::vec3 treeWind(const glm::mat4& model, float seconds) {
    glm::vec2 wind = Wind::sway(glm::vec2(model[3].x, model[3].z), seconds);
    glm::mat3 rotation = glm::mat3(model) / glm::length(glm::vec3(model[1]));
    glm::vec3 bend = glm::transpose(rotation) * glm::vec3(wind.x,0,wind.y);
    bend.y = 0;
    return bend;
}
inline RasterInstance windInstance(const glm::mat4& model, float current, float previous) {
    return {model, model, glm::vec4(treeWind(model,current),0), glm::vec4(treeWind(model,previous),0),
            glm::vec4(0)};
}

// How far a bough's leaves flutter. They are never still, and gusts cross the tree.
inline float leafFlutter(glm::vec3 bough, float seconds, float closeness) {
    constexpr float omega = 6.28318530718f / 128.f;
    return .013f * closeness * (.6f + .4f * std::sin(seconds*omega*21.f + glm::dot(bough, glm::vec3(.9f,.4f,.7f))));
}
