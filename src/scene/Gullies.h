#pragma once

#include "MacroTerrain.h"

// Side valleys: the branching gullies and rounded spurs that running water cuts
// over thousands of years. The storm in HydraulicErosion is far too short for
// them. Each point is lowered towards the next one downstream, faster the more
// ground drains through it, while soil creep rounds what is left between.
namespace Gullies {
struct Settings {
    float strength = 1;     // 0 leaves the ground alone
    float deepest = 2.4f;   // the most any point is lowered, world units
    float creep = 1;        // how far spurs and gully sides are rounded
};
struct Result {
    double removedVolume = 0;
    double elapsedMs = 0;
};

// Runs on settled ground, before refinement. Ground within the river's banks is
// left alone, as is any hollow that holds water, so lakes keep their size.
Result apply(MacroTerrain::Fields& fields, uint32_t seed, const MacroTerrain::River* river, const Settings& settings = {});
void validate(const Settings& settings);
}  // namespace Gullies
