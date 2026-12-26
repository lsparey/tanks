#pragma once

#include "Mesh.h"

// Boulders and loose stones: bodies of rock split along flat fracture planes,
// with ledges where a slab has broken away and softly worn edges.
//
// Vertex colours tint the ground's own rock picture, which basic.frag projects
// onto them. Texture coordinates carry how open to the sky a point is in x, and
// how readily moss grows there in y.
//
// The first half of the variants are worn, chunky boulders; the second half are
// flatter, sharper slabs of fresh scree. They are centred on the origin, about
// a unit in radius, and are placed with their lower half in the ground.
namespace RockGeometry {
constexpr int kVariants = 10;
// 5120, 1280 and 320 triangles for boulders, then 80 for loose stones.
constexpr int kLodCount = 4;
constexpr int kProxyLod = 2;
constexpr int kStoneLod = 3;

// Every level samples the same body. inset scales it, for the ray-traced
// stand-in that has to stay inside the visible surface.
Mesh::Geometry boulder(int variant, int lod, float inset = 1.0f);

// Radius of a centred circle kept inside the shape seen from above.
float inscribedRadius(const Mesh::Geometry& mesh);
}  // namespace RockGeometry
