#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

// The shape and finish that go with a painted colour texture, sharing its UVs
// (see surfaceTex in basic.frag). RGBA8: height gradient along U and V
// (0.5 = flat), roughness, and metalness.
namespace SurfaceMap {
struct Texel {
    float height = 0.0f;  // in widths of the texture
    float roughness = 0.8f;
    float metalness = 0.0f;
};

inline uint8_t byte(float v) { return uint8_t(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); }

// repeat: the texture tiles, so its opposite edges are neighbours.
inline std::vector<uint8_t> pack(const std::vector<Texel>& texels, int size, bool repeat) {
    std::vector<uint8_t> pixels(texels.size() * 4);
    auto wrap = [&](int i) { return repeat ? (i + size) % size : std::clamp(i, 0, size - 1); };
    auto height = [&](int x, int y) { return texels[size_t(wrap(y)) * size + wrap(x)].height; };
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            const size_t i = size_t(y) * size + x;
            pixels[i * 4] = byte(0.5f + 0.25f * size * (height(x + 1, y) - height(x - 1, y)));
            pixels[i * 4 + 1] = byte(0.5f + 0.25f * size * (height(x, y + 1) - height(x, y - 1)));
            pixels[i * 4 + 2] = byte(texels[i].roughness);
            // 0 is kept for "no map" (see kNone).
            pixels[i * 4 + 3] = std::max<uint8_t>(byte(texels[i].metalness), 1);
        }
    return pixels;
}

// One texel for draws that have no map of their own.
inline const std::vector<uint8_t> kNone = {128, 128, 0, 0};
}  // namespace SurfaceMap
