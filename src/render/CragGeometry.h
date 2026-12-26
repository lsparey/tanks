#pragma once

#include <functional>

#include "Mesh.h"

// Rock faces for the steep, bare ground: beds of broken stone standing out of
// the hillside as real ledges, and the blocks that have fallen from them.
//
// The ground itself is not changed. Stone is only built on faces too steep for
// a tank to climb, so it needs no collision of its own. Vertices use the same
// colour and texture coordinate meanings as RockGeometry.
namespace CragGeometry {
struct Ground {
    float halfSize = 0.0f;  // metres from the centre to the edge
    std::function<float(float, float)> height;
    std::function<glm::vec3(float, float)> normal;
    std::function<float(float, float)> bare;                 // 0 soil, 1 rock
    std::function<bool(glm::vec2, float)> allowed;           // centre, radius
};

// Tanks climb up to 38 degrees; only steeper ground is built on.
constexpr float kFaceNormalY = 0.78f;
constexpr float kChunkSize = 24.0f;  // metres; one draw and one visibility test each

struct Chunk {
    glm::vec3 center{0.0f};
    float radius = 0.0f;
    uint32_t firstIndex = 0, indexCount = 0;
};
struct FallenBlock {
    glm::vec2 position{0.0f};
    float yaw = 0.0f, scale = 0.0f;
};
struct Crags {
    Mesh::Geometry mesh;  // world space
    std::vector<Chunk> chunks;
    std::vector<FallenBlock> fallen;  // largest first
    int ledges = 0;
    glm::vec3 best{0.0f};     // the middle of the most built-up face
    glm::vec2 downhill{0.0f}; // away from that face; zero when there are none
};

Crags build(const Ground& ground, uint32_t seed);
}  // namespace CragGeometry
