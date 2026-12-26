#pragma once

#include "../scene/TerrainSurround.h"
#include "Mesh.h"

// What grows on the land outside the map: hedges round the fields, trees in the
// hedges, and woods. Seen only from a distance and never reached, so each plant
// is built once with the detail its distance deserves. Drawn only: there is no
// collision, and nothing is traced by rays.
//
// The fields themselves are painted on the ground by fields.glsl, which lays
// them out exactly as here. Vertices are as in PlantGeometry.
namespace Countryside {
constexpr float kClearStrip = 12.0f;   // bare grass outside the edge of the map
constexpr float kFurthest = 360.0f;    // from the centre; beyond is haze
constexpr int kSectors = 16;           // chunks round the map, in two rings

struct Chunk {
    glm::vec3 center{0.0f};
    float radius = 0.0f;
    uint32_t firstIndex = 0, indexCount = 0;
};
struct Land {
    Mesh::Geometry mesh;  // world space
    std::vector<Chunk> chunks;
    int trees = 0;
    float hedge = 0.0f;  // metres
};

// Where the layout starts, for the ground's vertices to pass to fields.glsl.
float layoutOffset(uint32_t seed);
// Position in the layout, and which field that is.
glm::vec2 layout(glm::vec2 xz, float offset);
glm::ivec2 fieldAt(glm::vec2 layoutPosition);

Land build(const TerrainSurround::Result& surround, float halfMap, uint32_t seed);
}  // namespace Countryside
