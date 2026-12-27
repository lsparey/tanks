#include "CrateTextureGenerator.h"

#include "SurfaceMap.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include <glm/glm.hpp>

namespace {

// Non-tileable value noise -- fine here since this texture is mapped
// exactly once per cube face (UV spans [0,1] with no repeat), unlike the
// other generators.
float hash(int x, int y) {
    uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h = h ^ (h >> 16);
    return static_cast<float>(h & 0xFFFFFFu) / static_cast<float>(0xFFFFFFu);
}

float smoothNoise(float x, float y) {
    int x0 = static_cast<int>(std::floor(x));
    int y0 = static_cast<int>(std::floor(y));
    float tx = x - static_cast<float>(x0);
    float ty = y - static_cast<float>(y0);
    float sx = tx * tx * (3.0f - 2.0f * tx);
    float sy = ty * ty * (3.0f - 2.0f * ty);
    float n00 = hash(x0, y0);
    float n10 = hash(x0 + 1, y0);
    float n01 = hash(x0, y0 + 1);
    float n11 = hash(x0 + 1, y0 + 1);
    float nx0 = n00 + sx * (n10 - n00);
    float nx1 = n01 + sx * (n11 - n01);
    return nx0 + sy * (nx1 - nx0);
}

float fbm(float x, float y, int octaves) {
    float sum = 0.0f;
    float amplitude = 0.5f;
    float frequency = 1.0f;
    float total = 0.0f;
    for (int i = 0; i < octaves; ++i) {
        sum += amplitude * smoothNoise(x * frequency, y * frequency);
        total += amplitude;
        amplitude *= 0.5f;
        frequency *= 2.0f;
    }
    return sum / total;
}

}  // namespace

CrateTextureGenerator::Maps CrateTextureGenerator::generate(uint32_t size) {
    Maps maps;
    maps.colour.resize(size_t(size) * size * 4);
    std::vector<SurfaceMap::Texel> surface(size_t(size) * size);

    // Rough-sawn softwood that has stood outside for a while.
    const glm::vec3 pale(0.50f, 0.345f, 0.185f), dark(0.255f, 0.155f, 0.072f), grey(0.345f, 0.290f, 0.215f);
    constexpr int kBoards = 4;
    constexpr float kFrame = 0.105f;       // width of the battens nailed over the ends of the boards
    constexpr float kFrameHeight = 0.020f;  // all lengths are in widths of the face
    constexpr float kGap = 0.0055f, kGapDepth = 0.022f;

    struct Wood {
        glm::vec3 colour;
        float height;
    };
    // A sawn length of wood: along runs down its grain, across from edge to edge.
    auto wood = [&](float along, float across, int id) {
        const float shift = hash(id, 77) * 40.0f;
        // Growth lines wander along the board, and part round a knot.
        float bend = fbm(along * 2.2f + shift, across * 5.0f + shift, 3) * 0.075f;
        float knot = 0.0f, ring = 0.0f;
        if (hash(id, 9) > 0.35f) {
            const glm::vec2 at(0.18f + 0.64f * hash(id, 5), 0.05f + 0.10f * hash(id, 3));
            const glm::vec2 d((along - at.x) * 0.62f, across - at.y);
            const float r = glm::length(d) / (0.013f + 0.009f * hash(id, 13));
            knot = 1.0f - glm::smoothstep(0.75f, 1.15f, r);
            ring = 0.5f + 0.5f * std::sin(r * 11.0f);
            bend += 0.030f * std::exp(-r * r * 0.10f) * (d.y > 0.0f ? 1.0f : -1.0f);
        }
        const float lines = 0.5f + 0.5f * std::sin((across + bend) * (190.0f + 90.0f * hash(id, 21)));
        const float growth = lines * lines * lines;
        const float fibre = fbm(along * 14.0f + shift, across * 420.0f, 2);
        const float stain = fbm(along * 3.0f + shift, across * 9.0f + 7.0f, 3);
        glm::vec3 colour = glm::mix(pale, dark, glm::clamp(0.12f + growth * 0.55f + (fibre - 0.5f) * 0.55f, 0.0f, 1.0f));
        colour = glm::mix(colour, grey, glm::smoothstep(0.42f, 0.72f, stain) * 0.6f);
        colour *= 0.82f + 0.34f * hash(id, 41);
        colour = glm::mix(colour, dark * (0.30f + 0.35f * ring), knot);
        // Soft wood wears away between the growth lines.
        return Wood{colour, 0.0011f * growth + 0.0012f * fibre + 0.0010f * knot};
    };

    for (uint32_t y = 0; y < size; ++y) {
        for (uint32_t x = 0; x < size; ++x) {
            const float u = (x + 0.5f) / size, v = (y + 0.5f) / size;
            const size_t index = size_t(y) * size + x;
            const int board = std::min(int(v * kBoards), kBoards - 1);
            const float edgeU = std::min(u, 1.0f - u), edgeV = std::min(v, 1.0f - v);
            const bool upright = edgeU < kFrame, rail = !upright && edgeV < kFrame;
            const float ragged = (fbm(u * 60.0f, v * 60.0f, 2) - 0.5f) * 0.004f;

            glm::vec3 colour;
            float height, shade = 1.0f;
            if (upright || rail) {
                const Wood w = upright ? wood(v, edgeU, u < 0.5f ? 101 : 102) : wood(u, edgeV, v < 0.5f ? 103 : 104);
                colour = w.colour * 0.92f;
                height = kFrameHeight + w.height;
                // Where a rail meets an upright, and the batten's inner edge.
                const float joint = upright ? 1.0f : std::abs(edgeU - kFrame);
                const float inner = kFrame - (upright ? edgeU : edgeV) + ragged;
                const float seam = 1.0f - glm::smoothstep(0.0015f, 0.0045f, joint);
                height -= seam * 0.010f + (1.0f - glm::smoothstep(0.0f, 0.006f, inner)) * 0.006f;
                shade *= 1.0f - 0.65f * seam;
            } else {
                const float across = v - float(board) / kBoards;
                const Wood w = wood(u, across, board);
                const float toGap = std::min(across, 1.0f / kBoards - across) + ragged;
                colour = w.colour;
                height = w.height + 0.0035f * hash(board, 61);  // no two boards lie quite level
                const float gap = 1.0f - glm::smoothstep(kGap * 0.45f, kGap, toGap);
                height -= gap * kGapDepth + (1.0f - glm::smoothstep(kGap, kGap + 0.010f, toGap)) * 0.0025f;
                // Little light gets into the gaps or under the battens.
                shade *= (1.0f - 0.90f * gap) * glm::mix(0.72f, 1.0f, glm::smoothstep(kGap, kGap + 0.022f, toGap));
                const float under = std::min(edgeU, edgeV) - kFrame;
                shade *= glm::mix(0.45f, 1.0f, glm::smoothstep(0.0f, 0.030f, under));
            }
            // Corners and edges are knocked round and rubbed pale.
            const float edge = std::min(edgeU, edgeV) + ragged * 1.5f;
            const float rounded = 1.0f - glm::smoothstep(0.0f, 0.016f, edge);
            height -= rounded * rounded * 0.010f;
            colour = glm::mix(colour, pale * 1.12f, rounded * 0.55f);
            // Splashed and damp towards the bottom.
            colour *= glm::mix(glm::vec3(1.0f), glm::vec3(0.66f, 0.60f, 0.52f),
                               glm::smoothstep(0.70f, 1.02f, v + (fbm(u * 7.0f + 3.0f, v * 7.0f, 3) - 0.5f) * 0.35f));

            float roughness = 0.82f, metalness = 0.0f;
            // Two nails through each upright into every board, and rust below them.
            for (int side = 0; side < 2; ++side)
                for (int n = 0; n < kBoards * 2; ++n) {
                    const glm::vec2 nail((side ? 1.0f - kFrame * 0.5f : kFrame * 0.5f) + (hash(n, side + 31) - 0.5f) * 0.022f,
                                         (n + 0.5f + (hash(n, side + 53) - 0.5f) * 0.25f) / (kBoards * 2));
                    const glm::vec2 d(u - nail.x, v - nail.y);
                    const float r = glm::length(d) / 0.0085f;
                    if (d.y > 0.0f && d.y < 0.06f && std::abs(d.x) < 0.006f) {
                        const float run = (1.0f - d.y / 0.06f) * (1.0f - std::abs(d.x) / 0.006f);
                        colour = glm::mix(colour, glm::vec3(0.16f, 0.065f, 0.025f), run * 0.55f);
                    }
                    if (r > 1.7f) continue;
                    const float head = 1.0f - glm::smoothstep(0.85f, 1.0f, r);
                    height += head * 0.0035f * std::sqrt(std::max(0.0f, 1.0f - r * r * 0.8f)) -
                              (1.0f - head) * (1.0f - glm::smoothstep(1.0f, 1.7f, r)) * 0.003f;
                    colour = glm::mix(colour, glm::vec3(0.20f, 0.185f, 0.17f), head);
                    shade *= glm::mix(0.55f, 1.0f, std::max(head, glm::smoothstep(1.0f, 1.7f, r)));
                    roughness = glm::mix(roughness, 0.42f, head);
                    metalness = std::max(metalness, 0.8f * head);
                }
            colour *= shade;
            for (int c = 0; c < 3; ++c) maps.colour[index * 4 + c] = SurfaceMap::byte(colour[c]);
            maps.colour[index * 4 + 3] = 255;
            surface[index] = {height, roughness, metalness};
        }
    }
    maps.surface = SurfaceMap::pack(surface, int(size), /*repeat=*/false);
    return maps;
}

namespace {

// Signed-distance primitives in icon space: the face's centre is the origin
// and a unit distance is kIconRadius of the face, so every icon is designed
// inside roughly the unit disc and sits clear of the frame/nails.
constexpr float kIconRadius = 0.30f;

float sdCircle(glm::vec2 p, glm::vec2 c, float r) { return glm::length(p - c) - r; }
float sdRoundedBox(glm::vec2 p, glm::vec2 c, glm::vec2 half, float r) {
    glm::vec2 q = glm::abs(p - c) - half + glm::vec2(r);
    return glm::length(glm::max(q, glm::vec2(0.0f))) + std::min(std::max(q.x, q.y), 0.0f) - r;
}
float sdSegment(glm::vec2 p, glm::vec2 a, glm::vec2 b, float thickness) {
    glm::vec2 pa = p - a, ba = b - a;
    float h = glm::clamp(glm::dot(pa, ba) / glm::dot(ba, ba), 0.0f, 1.0f);
    return glm::length(pa - ba * h) - thickness;
}
float sdRing(glm::vec2 p, glm::vec2 c, float r, float thickness) {
    return std::abs(glm::length(p - c) - r) - thickness;
}
// Filled triangle: for a convex shape the distance is the largest of the
// signed distances to its edge lines (exact inside, an upper bound outside
// near the corners -- adequate at the anti-aliasing widths used here).
float sdTriangle(glm::vec2 p, glm::vec2 a, glm::vec2 b, glm::vec2 c) {
    // Orient CCW so every inward-facing edge normal points the same way.
    if ((b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x) < 0.0f) std::swap(b, c);
    float d = -1e9f;
    for (auto [e0, e1] : {std::pair{a, b}, std::pair{b, c}, std::pair{c, a}}) {
        glm::vec2 edge = e1 - e0;
        glm::vec2 outward = glm::normalize(glm::vec2(edge.y, -edge.x));
        d = std::max(d, glm::dot(p - e0, outward));
    }
    return d;
}

}  // namespace

// Distance (negative inside) to the power-up's glyph. Each is a small
// composition of the primitives above; shapes were chosen to read at a
// glance from tank distance and to differ in silhouette, not just colour.
float CrateTextureGenerator::iconDistance(PowerUpType type, glm::vec2 p) {
    switch (type) {
        case PowerUpType::ExtraShell: {
            // Bullet-shaped shell (rounded nose, squared base with a driving
            // band) with a "+" beside it.
            glm::vec2 s(-0.28f, 0.05f);
            float body = sdRoundedBox(p, s + glm::vec2(0.0f, 0.15f), glm::vec2(0.20f, 0.42f), 0.05f);
            float nose = sdCircle(p, s + glm::vec2(0.0f, -0.30f), 0.20f);
            float band = sdRoundedBox(p, s + glm::vec2(0.0f, 0.36f), glm::vec2(0.26f, 0.06f), 0.02f);
            float shell = std::min({body, nose, band});
            glm::vec2 c(0.48f, -0.30f);
            float plus = std::min(sdRoundedBox(p, c, glm::vec2(0.27f, 0.07f), 0.02f),
                                  sdRoundedBox(p, c, glm::vec2(0.07f, 0.27f), 0.02f));
            return std::min(shell, plus);
        }
        case PowerUpType::IncreasedDamage: {
            // Eight-point starburst: a blast.
            float r = glm::length(p);
            float a = std::atan2(p.y, p.x);
            float spikes = 0.45f + 0.45f * (0.5f + 0.5f * std::cos(8.0f * a));
            return r - spikes;
        }
        case PowerUpType::LargerSplash: {
            // Expanding shockwave: a core plus two rings, the outer one heavier.
            return std::min({sdCircle(p, glm::vec2(0.0f), 0.16f), sdRing(p, glm::vec2(0.0f), 0.50f, 0.06f),
                             sdRing(p, glm::vec2(0.0f), 0.86f, 0.09f)});
        }
        case PowerUpType::AimAssist: {
            // Ballistic arc ending in an arrowhead -- literally what the
            // power-up draws on the HUD. A solid polyline rather than dots:
            // at crate-on-the-horizon sizes a line leads the eye into the
            // arrowhead, where detached dots read as a separate mark.
            auto arc = [](float t) {
                float x = -0.88f + 1.76f * t;
                float k = 2.0f * t - 1.0f;
                return glm::vec2(x, 0.42f - 0.85f * (1.0f - k * k));
            };
            constexpr int kSegments = 12;
            constexpr float kLineEnd = 0.84f;  // the arrowhead covers the rest
            float d = 1e9f;
            for (int i = 0; i < kSegments; ++i) {
                float t0 = kLineEnd * static_cast<float>(i) / kSegments;
                float t1 = kLineEnd * static_cast<float>(i + 1) / kSegments;
                d = std::min(d, sdSegment(p, arc(t0), arc(t1), 0.07f));
            }
            glm::vec2 tip = arc(1.0f);
            glm::vec2 dir = glm::normalize(tip - arc(0.80f));
            glm::vec2 perp(-dir.y, dir.x);
            glm::vec2 back = tip - dir * 0.40f;
            return std::min(d, sdTriangle(p, tip, back + perp * 0.21f, back - perp * 0.21f));
        }
        case PowerUpType::TighterAccuracy: {
            // Crosshair: ring, centre dot and four ticks crossing the ring.
            float d = std::min(sdRing(p, glm::vec2(0.0f), 0.60f, 0.08f), sdCircle(p, glm::vec2(0.0f), 0.14f));
            for (glm::vec2 axis : {glm::vec2(1, 0), glm::vec2(0, 1)})
                d = std::min({d, sdSegment(p, axis * 0.42f, axis * 0.92f, 0.08f),
                              sdSegment(p, -axis * 0.42f, -axis * 0.92f, 0.08f)});
            return d;
        }
        case PowerUpType::MoreFuel: {
            // Jerry can: body with the pressed "X" ribs, top handle and spout.
            glm::vec2 c(0.0f, 0.14f);
            float body = sdRoundedBox(p, c, glm::vec2(0.52f, 0.52f), 0.09f);
            float handle = sdRoundedBox(p, glm::vec2(-0.12f, -0.50f), glm::vec2(0.34f, 0.10f), 0.05f);
            float spout = sdRoundedBox(p, glm::vec2(0.40f, -0.52f), glm::vec2(0.10f, 0.14f), 0.03f);
            float d = std::min({body, handle, spout});
            // Ribs are cut out of the body (wood shows through) rather than
            // painted, so the can keeps a solid outline.
            float rib = std::min(sdSegment(p, c + glm::vec2(-0.30f, -0.30f), c + glm::vec2(0.30f, 0.30f), 0.06f),
                                 sdSegment(p, c + glm::vec2(-0.30f, 0.30f), c + glm::vec2(0.30f, -0.30f), 0.06f));
            return std::max(d, -rib);
        }
    }
    return 1e9f;
}

glm::vec3 CrateTextureGenerator::iconPaint(PowerUpType type) {
    switch (type) {
        case PowerUpType::ExtraShell: return {0.92f, 0.92f, 0.88f};      // white
        case PowerUpType::IncreasedDamage: return {0.82f, 0.16f, 0.12f}; // red
        case PowerUpType::LargerSplash: return {0.93f, 0.52f, 0.12f};    // orange
        case PowerUpType::AimAssist: return {0.30f, 0.78f, 0.72f};       // teal (HUD accent)
        case PowerUpType::TighterAccuracy: return {0.35f, 0.72f, 0.28f}; // green
        case PowerUpType::MoreFuel: return {0.30f, 0.55f, 0.92f};        // blue (HUD fuel gauge)
    }
    return glm::vec3(1.0f);
}

std::vector<uint8_t> CrateTextureGenerator::stampIcon(const std::vector<uint8_t>& base, uint32_t size,
                                                      PowerUpType type) {
    std::vector<uint8_t> pixels = base;
    const glm::vec3 paint = iconPaint(type);
    // Anti-aliasing width of ~1.2 texels, expressed in icon units.
    const float aa = 1.2f / (static_cast<float>(size) * kIconRadius);
    for (uint32_t y = 0; y < size; ++y) {
        for (uint32_t x = 0; x < size; ++x) {
            float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(size);
            float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(size);
            glm::vec2 p = (glm::vec2(u, v) - glm::vec2(0.5f)) / kIconRadius;
            float d = iconDistance(type, p);
            if (d >= aa) continue;
            float coverage = 1.0f - glm::smoothstep(-aa, aa, d);
            // Spray-stencil wear: thin the paint over the grain's ridges so it
            // sits on the wood rather than floating over it.
            float wear = 0.78f + 0.22f * fbm(u * 38.0f + 5.3f, v * 38.0f + 2.1f, 2);
            size_t idx = (static_cast<size_t>(y) * size + x) * 4;
            glm::vec3 wood(pixels[idx] / 255.0f, pixels[idx + 1] / 255.0f, pixels[idx + 2] / 255.0f);
            float lum = glm::dot(wood, glm::vec3(0.3f, 0.59f, 0.11f));
            glm::vec3 color = glm::mix(wood, paint * (0.80f + 0.45f * lum), coverage * wear);
            pixels[idx + 0] = static_cast<uint8_t>(glm::clamp(color.r, 0.0f, 1.0f) * 255.0f);
            pixels[idx + 1] = static_cast<uint8_t>(glm::clamp(color.g, 0.0f, 1.0f) * 255.0f);
            pixels[idx + 2] = static_cast<uint8_t>(glm::clamp(color.b, 0.0f, 1.0f) * 255.0f);
        }
    }
    return pixels;
}
