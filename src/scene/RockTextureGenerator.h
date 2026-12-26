#pragma once

#include <cstdint>
#include <vector>

// Procedurally generates a mottled grey RGBA8 texture for boulder and
// stone meshes: large-scale value-noise patches plus a sharper, higher-contrast
// speckle. The ground's own gravel and rock come from GroundMaterials.
//
// `variant` selects both a different color palette and a shifted noise
// seed, so a handful of variants read as genuinely different gravel
// (darker/wetter-looking vs. lighter/dustier) -- see Terrain's
// patch-blended painting in basic.frag.
class RockTextureGenerator {
public:
    static std::vector<uint8_t> generate(uint32_t size, uint32_t variant = 0);
};
