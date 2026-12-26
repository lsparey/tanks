#pragma once

#include "../scene/TerrainSurround.h"
#include "Mesh.h"

#include <optional>

// What stands on the land outside the map: hedges round the fields, trees in the
// hedges, woods, a few farms and a village. Seen only from a distance and never reached, so each plant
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
// Light reaching the ground beneath all of that, over kShadeWidth centred on the
// map: red is the share of sunlight, green of skylight. Blue
// is 0 on lanes and yards. RGBA8, 255 is open.
// Baked, since neither the sun nor these plants ever move.
constexpr int kShadeSide = 1536;
constexpr float kShadeWidth = 2.0f * (kFurthest + 24.0f);  // as in basic.frag
struct Land {
    Mesh::Geometry mesh;  // world space
    std::vector<Chunk> chunks;
    int trees = 0;
    float hedge = 0.0f;  // metres
    // Where hedges cross the clear strip. They are not part of the mesh, since
    // here they must match the ones inside the map (see Hedgerows).
    struct Join {
        glm::vec3 foot, along;
        float height;
        std::optional<int> line;  // as in Boundary
    };
    std::vector<Join> joins;
    std::vector<glm::vec3> farms;      // the middle of each yard
    std::optional<glm::vec3> village;  // by the church
    std::vector<uint8_t> shade;
};

// Where the layout starts, for the ground's vertices to pass to fields.glsl.
float layoutOffset(uint32_t seed);
// Position in the layout, and which field that is.
glm::vec2 layout(glm::vec2 xz, float offset);
glm::ivec2 fieldAt(glm::vec2 layoutPosition);
glm::vec2 world(glm::vec2 layoutPosition, float offset);  // and back

// A hedge along one side of a field, from and to in the layout.
constexpr float kGateway = 2.0f;  // half the width of the gap in each
struct Boundary {
    glm::vec2 from, to;
    int id;
    std::optional<int> line;  // shared by those that run on from each other, along a row of fields
    float height, gate;  // gate: how far along it is, from 0 to 1
    glm::vec3 color;
};
// Every hedge that comes within a square of this half width round the middle of
// the map. Some old hedges have been grubbed up, and are left out.
std::vector<Boundary> boundaries(float offset, float half);

// sunlight is the direction the light travels.
Land build(const TerrainSurround::Result& surround, float halfMap, uint32_t seed, glm::vec3 sunlight);
}  // namespace Countryside
