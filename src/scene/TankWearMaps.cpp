#include "TankWearMaps.h"

#include "SurfaceMap.h"
#include "TileNoise.h"

#include <algorithm>
#include <random>

using namespace TileNoise;

namespace {
// Fine scratches: straight, tapering at both ends, and wrapped round the tile.
// mask holds how deep each texel is scored.
void scratch(std::vector<float>& mask, int size, int count, float shortest, float longest, bool aligned, uint32_t seed) {
    std::mt19937 rng(seed);
    auto between = [&](float low, float high) { return std::uniform_real_distribution<float>(low, high)(rng); };
    for (int i = 0; i < count; ++i) {
        const glm::vec2 from(between(0, 1), between(0, 1));
        const float angle = aligned ? between(-0.12f, 0.12f) : between(0.0f, 6.2831853f), length = between(shortest, longest);
        const glm::vec2 way(std::cos(angle), std::sin(angle));
        const float depth = between(0.25f, 1.0f);
        const int steps = int(length * size * 1.5f) + 1;
        for (int k = 0; k <= steps; ++k) {
            const float t = float(k) / steps;
            const glm::vec2 at = (from + way * length * t) * float(size);
            float& texel = mask[size_t(wrap(int(std::floor(at.y)), size)) * size + wrap(int(std::floor(at.x)), size)];
            texel = std::max(texel, depth * std::min(1.0f, 5.0f * std::min(t, 1.0f - t)));
        }
    }
}
}  // namespace

std::vector<uint8_t> TankWearMaps::armour(int size) {
    std::vector<float> scratches(size_t(size) * size, 0.0f);
    scratch(scratches, size, 130, 0.01f, 0.07f, false, 11u);
    std::vector<SurfaceMap::Texel> texels(scratches.size());
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            const glm::vec2 uv((x + 0.5f) / size, (y + 0.5f) / size);
            // Rolled plate is never quite flat, and shows it in a low light.
            const float swell = fbm(uv, 7, 7, 2, 21u);
            const float grit = fbm(uv, 160, 160, 2, 22u);
            const float patch = fbm(uv, 5, 5, 4, 23u), smear = fbm(uv, 18, 18, 3, 24u);
            // Chips come in clusters, each with a ragged outline.
            const float cluster = glm::smoothstep(0.56f, 0.74f, fbm(uv, 9, 9, 2, 25u));
            const float chip = glm::smoothstep(0.70f - 0.09f * cluster, 0.73f - 0.09f * cluster, fbm(uv, 130, 130, 3, 26u));
            const float score = scratches[size_t(y) * size + x];
            const float bare = std::max(chip, score * 0.55f);
            texels[size_t(y) * size + x] = {
                0.0040f * swell + 0.00018f * grit - 0.0002f * chip - 0.0003f * score,
                0.5f + (patch - 0.5f) * 0.75f + (smear - 0.5f) * 0.35f + (grit - 0.5f) * 0.20f - 0.15f * bare, bare};
        }
    return SurfaceMap::pack(texels, size, /*repeat=*/true);
}

std::vector<uint8_t> TankWearMaps::metal(int size) {
    std::vector<float> scratches(size_t(size) * size, 0.0f);
    scratch(scratches, size, 110, 0.03f, 0.22f, true, 31u);
    std::vector<SurfaceMap::Texel> texels(scratches.size());
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            const glm::vec2 uv((x + 0.5f) / size, (y + 0.5f) / size);
            const float pits = fbm(uv, 60, 60, 3, 32u), patch = fbm(uv, 7, 7, 4, 33u);
            const float worn = glm::smoothstep(0.50f, 0.66f, fbm(uv, 12, 12, 3, 34u));
            const float score = scratches[size_t(y) * size + x];
            texels[size_t(y) * size + x] = {0.0011f * pits - 0.0006f * score,
                                            0.5f + (patch - 0.5f) * 0.7f + (pits - 0.5f) * 0.35f - 0.18f * std::max(worn, score),
                                            std::max(worn * 0.8f, score * 0.7f)};
        }
    return SurfaceMap::pack(texels, size, /*repeat=*/true);
}
