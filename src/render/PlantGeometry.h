#pragma once

#include <cstdint>

#include "Mesh.h"

// Small plants that stand in the grass, leaf by leaf and blade by blade.
//
// Colours are final albedo: these meshes use no texture. Their texture
// coordinates tell basic.frag how to light them, as grass is lit: x is how
// open to the light a point is, from 0 deep inside to 1 at the outer tips, and
// y is 1 for thin leaves the sun shines through, 0 for solid parts.
//
// The roots are at y = 0. Every level of detail grows from the same seed, with
// fewer and larger leaves further away, so the outline and colour hold.
namespace PlantGeometry {
constexpr int kLodCount = 3;
constexpr int kShrubVariants = 6;
constexpr int kReedVariants = 6;

// Rounded, tall and sprawling bushes, about a unit across.
Mesh::Geometry shrub(int variant, int lod);
// A clump of waterside reeds with bulrush heads, just over a unit tall.
Mesh::Geometry reeds(int variant, int lod);
}  // namespace PlantGeometry
