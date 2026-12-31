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
// A length of field hedge along x, two units long and one high, with ragged ends
// that run into the next. It has more levels of detail than the others,
// since hedges run far into the distance.
constexpr int kHedgeVariants = 4, kHedgeLodCount = 5;
Mesh::Geometry hedge(int variant, int lod);
// A clump of waterside reeds with bulrush heads, just over a unit tall.
Mesh::Geometry reeds(int variant, int lod);
// A patch of water lily leaves lying on the water at y = 0, some with a flower.
constexpr int kLilyVariants = 5;
constexpr float kLilyRadius = 0.62f;
Mesh::Geometry lilies(int variant, int lod);
// Taller weeds, two variants of each kind: a clump of nettles, a thistle in
// flower, a dock gone to seed, a fern for under the trees, cow parsley,
// a foxglove, and a mound of brambles.
enum class Weed { Nettle, Thistle, Dock, Fern, CowParsley, Foxglove, Bramble };
constexpr int kWeedVariants = 14;
Mesh::Geometry weed(int variant, int lod);
}  // namespace PlantGeometry
