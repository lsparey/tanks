#pragma once

#include <cstdint>
#include <cstddef>
#include <vector>

// Produces a flat, row-major grid of height values: gentle rolling hills
// (a hand-rolled sum of sines) as a base layer, plus a raised flat-topped
// plateau, one or two isolated higher peaks, tank-sized folds in the ground
// (GroundRelief), and a level river winding across the map in a broad valley.
// Major raised features stay away from the world origin so the tank's spawn
// point lands on the plain rolling-hills base -- see generateHills' comments.
// `seed` randomizes frequencies/phases/offsets throughout so different
// seeds give visibly different layouts.
class HeightmapGenerator {
public:
    struct Heightmap {
        int resolution = 0;   // samples per side; grid is resolution x resolution
        float worldSize = 0;  // total width/depth in world units, centered at origin
        std::vector<float> heights;  // size resolution*resolution

        float at(int i, int j) const { return heights[static_cast<size_t>(j) * resolution + i]; }
    };

    static Heightmap generateHills(int resolution, float worldSize, float amplitude,
                                    uint32_t seed);
};
