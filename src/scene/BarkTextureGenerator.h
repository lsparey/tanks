#pragma once

#include <cstdint>
#include <vector>

#include "TreeGenerator.h"

// Paints tree bark and the relief to match: deep winding furrows for oak, a
// lattice of ridges for ash, and flaking plates for pine. Both textures tile.
// V runs up the trunk.
class BarkTextureGenerator {
public:
    struct Maps {
        std::vector<uint8_t> colour, surface;  // RGBA8; see SurfaceMap for the second
    };
    static Maps generate(uint32_t size, TreeGenerator::Species species, uint32_t seed);
};
