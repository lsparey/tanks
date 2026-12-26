#pragma once

#include <random>
#include <vector>

#include "Mesh.h"

// Farm and village buildings for the land outside the map, simple enough for
// their distance: walls, roofs, chimneys, and dark panes for doors and windows.
// Sized to the trees around them, about a third of a metre to the unit.
namespace Buildings {
enum class Kind { House, Barn, Shed, Church };

// Marks a vertex as masonry in uv.y, where plants have their thinness.
constexpr float kMasonry = -1.0f;

// A solid box, for the shade a building casts.
struct Block {
    glm::vec3 center, radii;  // half sizes: along, up, across
    glm::vec3 along;
};

// Radius of ground to keep clear.
float reach(Kind kind);
// Adds one building standing on foot, its long side running along a level
// unit direction.
void add(Mesh::Geometry& mesh, std::vector<Block>& blocks, Kind kind, glm::vec3 foot, glm::vec2 along,
         std::mt19937& rng);
}  // namespace Buildings
