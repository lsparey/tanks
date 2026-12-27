#pragma once

#include <cmath>
#include <cstdint>

#include <glm/glm.hpp>

// Noise for painting textures that tile: uv runs from 0 to 1 over the texture.
namespace TileNoise {
inline float hash(int x, int y, uint32_t seed) {
    uint32_t h = uint32_t(x) * 374761393u + uint32_t(y) * 668265263u + seed * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= h >> 16;
    return float(h & 0xFFFFFFu) / float(0xFFFFFFu);
}

inline int wrap(int i, int period) { return ((i % period) + period) % period; }

// Value noise with nx by ny cells over the texture, which it tiles.
inline float noise(glm::vec2 uv, int nx, int ny, uint32_t seed) {
    const float x = uv.x * nx, y = uv.y * ny;
    const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
    glm::vec2 f(x - x0, y - y0);
    f = f * f * (3.0f - 2.0f * f);
    auto at = [&](int dx, int dy) { return hash(wrap(x0 + dx, nx), wrap(y0 + dy, ny), seed); };
    return glm::mix(glm::mix(at(0, 0), at(1, 0), f.x), glm::mix(at(0, 1), at(1, 1), f.x), f.y);
}

inline float fbm(glm::vec2 uv, int nx, int ny, int octaves, uint32_t seed) {
    float sum = 0.0f, weight = 0.5f, total = 0.0f;
    for (int i = 0; i < octaves; ++i, weight *= 0.5f) {
        sum += weight * noise(uv, nx << i, ny << i, seed + uint32_t(i) * 17u);
        total += weight;
    }
    return sum / total;
}
}  // namespace TileNoise
