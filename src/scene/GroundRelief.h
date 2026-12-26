#pragma once

#include <cstdint>
#include <vector>

// Folds in the ground about the size of a tank: knolls, low scarps,
// shallow hollows, and breaks of slope along a hillside. Enough to hide a hull
// behind, gentle enough to drive over. Both map generators use it.
//
// Hollows are kept shallower than the rises are tall, since the advanced map
// fills in any dip too small for a proper lake.
namespace GroundRelief {
struct Settings {
    float strength = 1.0f;   // 0 leaves the ground alone
    float clearRadius = 0;   // level ground kept at the origin, for a spawn there
    // Leave the lines that water drains along as they are. Otherwise a knoll
    // can dam one, and on a plain that floods a good part of the map.
    bool keepDrainage = false;
};

// The change in height at each point of a square n x n grid of heights centred
// on the origin. It depends on position, not on the grid's spacing, and fades
// out towards playableHalf so that the land outside carries on smoothly. Ground
// that is already steep is left alone.
std::vector<float> offsets(const std::vector<float>& heights, int n, float spacing, float playableHalf,
                           uint32_t seed, const Settings& settings = {});
}  // namespace GroundRelief
