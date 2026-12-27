#pragma once

#include <cstdint>
#include <vector>

// Relief and finish for the tank, laid over its camouflage and gunmetal. Both
// tile. Packed as in SurfaceMap, except that roughness is relative: 0.5 leaves
// the part's own, and that the last channel is how much paint or grime has been
// worn off to show metal.
namespace TankWearMaps {
std::vector<uint8_t> armour(int size);  // brushed-on paint over rolled plate
std::vector<uint8_t> metal(int size);   // machined and rubbed steel
}  // namespace TankWearMaps
