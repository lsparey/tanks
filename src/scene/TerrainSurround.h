#pragma once

#include <functional>
#include <optional>

#include "TerrainGenerator.h"

// Scenery-only land outside the playable square: a ring mesh that starts on
// the terrain's own edge vertices, coarsens outwards and ends in distant hills
// that fade into the haze. It has no collision, water, ray tracing or gameplay
// role; TerrainSurface still clamps queries to its edge.
namespace TerrainSurround {
// Distance from the origin to the outermost ring, in world units. The camera's
// far plane must reach this from anywhere in the play area.
inline constexpr float kOuterRadius = 670.0f;
inline constexpr int kColumns = 512; // points around each ring; a multiple of 4 keeps the square's corners

struct Result {
    // Upward winding and unit normals, as TerrainGenerator::buildMesh. The
    // terrain shader maps textures by world position, so uv.x instead carries
    // ground moisture [0,1] for the shores continued below.
    TerrainGenerator::MeshData ground;
    TerrainWater::Mesh water; // still surface, exactly level with the lake it continues
};

// macro continues the map's own landform outwards; null (legacy terrain) uses
// generic rolling hills. waterLevel reports standing water at a point: a lake
// cut off by the edge carries on for a short way and closes in a curved shore. A
// river, which is the only water at the edge of a basic map, winds on out of sight.
Result build(const TerrainSurface& ground, uint32_t seed, const MacroTerrain::Settings* macro,
             const std::function<std::optional<float>(float, float)>& waterLevel);
} // namespace TerrainSurround
