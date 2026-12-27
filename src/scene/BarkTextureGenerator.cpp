#include "BarkTextureGenerator.h"

#include "SurfaceMap.h"
#include "TileNoise.h"

#include <algorithm>
#include <cmath>

#include <glm/glm.hpp>

using namespace TileNoise;

namespace {
// Distance from the nearest crack between irregular plates, and which plate.
glm::vec2 plates(glm::vec2 uv, int nx, int ny, uint32_t seed) {
    const glm::vec2 p = uv * glm::vec2(nx, ny);
    const int x0 = int(std::floor(p.x)), y0 = int(std::floor(p.y));
    float nearest = 9.0f, second = 9.0f, id = 0.0f;
    for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx) {
            const int cx = wrap(x0 + dx, nx), cy = wrap(y0 + dy, ny);
            const glm::vec2 centre(x0 + dx + 0.12f + 0.76f * hash(cx, cy, seed), y0 + dy + 0.12f + 0.76f * hash(cx, cy, seed + 1));
            const float d = glm::distance(p, centre);
            if (d < nearest) second = nearest, nearest = d, id = hash(cx, cy, seed + 2);
            else second = std::min(second, d);
        }
    return {second - nearest, id};
}
}  // namespace

BarkTextureGenerator::Maps BarkTextureGenerator::generate(uint32_t size, TreeGenerator::Species species, uint32_t seed) {
    using Species = TreeGenerator::Species;
    constexpr float kPi = 3.14159265f;
    glm::vec3 ridge(0.262f, 0.200f, 0.132f), furrow(0.142f, 0.104f, 0.066f);
    if (species == Species::Ash) ridge = {0.285f, 0.246f, 0.180f}, furrow = {0.165f, 0.137f, 0.096f};
    if (species == Species::Pine) ridge = {0.270f, 0.172f, 0.108f}, furrow = {0.110f, 0.064f, 0.038f};
    const float depth = species == Species::Oak ? 0.013f : species == Species::Ash ? 0.009f : 0.011f;  // widths

    Maps maps;
    maps.colour.resize(size_t(size) * size * 4);
    std::vector<SurfaceMap::Texel> surface(size_t(size) * size);
    for (uint32_t y = 0; y < size; ++y)
        for (uint32_t x = 0; x < size; ++x) {
            const glm::vec2 uv((x + 0.5f) / size, (y + 0.5f) / size);
            const float wander = fbm(uv, 5, 2, 4, seed) - 0.5f, wander2 = fbm(uv, 5, 2, 4, seed + 90) - 0.5f;
            const float fine = fbm(uv, 26, 13, 3, seed + 5), fibre = fbm(uv, 64, 7, 2, seed + 6);
            float high, tone = 0.5f;  // high: 0 in the bottom of a furrow, 1 on top of a ridge
            if (species == Species::Pine) {
                const glm::vec2 plate = plates(uv + glm::vec2(wander, wander2) * 0.12f, 8, 5, seed + 3);
                high = glm::smoothstep(0.02f, 0.30f, plate.x + (fine - 0.5f) * 0.14f);
                tone = plate.y;
                // Thin flakes lie over each other on a plate.
                high -= 0.22f * glm::smoothstep(0.48f, 0.54f, fbm(uv, 9, 14, 2, seed + 8));
            } else if (species == Species::Ash) {
                const float a = std::abs(std::sin(kPi * (11.0f * uv.x + 2.0f * uv.y + wander * 3.4f)));
                const float b = std::abs(std::sin(kPi * (11.0f * uv.x - 2.0f * uv.y + wander2 * 3.4f)));
                high = glm::smoothstep(0.10f, 0.75f, std::min(a, b) + (fine - 0.5f) * 0.35f);
            } else {
                const float a = std::abs(std::sin(kPi * (12.0f * uv.x + wander * 3.2f)));
                const float b = std::abs(std::sin(kPi * (9.0f * uv.x + uv.y + wander2 * 3.2f)));
                // Short cracks break the long ridges up.
                const float cracks = glm::smoothstep(0.0f, 0.10f, std::abs(fbm(uv, 7, 11, 2, seed + 7) - 0.5f));
                high = glm::smoothstep(0.08f, 0.62f, std::min(a, 0.18f + b) + (fine - 0.5f) * 0.30f) * glm::mix(0.62f, 1.0f, cracks);
            }
            high = std::clamp(high, 0.0f, 1.0f);
            glm::vec3 colour = glm::mix(furrow, ridge, high * high * (0.55f + 0.45f * high));
            colour *= 0.56f + 0.46f * fine + 0.40f * fibre;
            if (species == Species::Pine)  // fresh orange where flakes have come away
                colour = glm::mix(colour, colour * glm::vec3(1.45f, 0.98f, 0.70f), glm::smoothstep(0.55f, 0.95f, tone));
            // Grey-green lichen and algae on the ridges, in patches.
            const float lichen = glm::smoothstep(0.52f, 0.70f, fbm(uv, 3, 3, 4, seed + 9)) * high * (species == Species::Pine ? 0.25f : 0.55f);
            colour = glm::mix(colour, glm::vec3(0.185f, 0.205f, 0.115f) * (0.7f + 0.6f * fine), lichen);
            const size_t index = size_t(y) * size + x;
            for (int c = 0; c < 3; ++c) maps.colour[index * 4 + c] = SurfaceMap::byte(colour[c]);
            maps.colour[index * 4 + 3] = 255;
            surface[index] = {depth * high + 0.004f * fine + 0.002f * fibre, glm::mix(0.95f, 0.76f, high), 0.0f};
        }
    maps.surface = SurfaceMap::pack(surface, int(size), /*repeat=*/true);
    return maps;
}
