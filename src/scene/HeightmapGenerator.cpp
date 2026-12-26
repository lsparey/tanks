#include "HeightmapGenerator.h"

#include "GroundRelief.h"
#include "HeightmapFlood.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <random>

#include <glm/glm.hpp>

namespace {

// Same hash/smoothNoise/fbm shape used by the texture generators (see
// BarkTextureGenerator.cpp) -- not tileable/periodic here since the
// heightmap is a single finite grid, not a repeating texture, so there's no
// wrapLattice step.
float hashF(int x, int y) {
    uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h = h ^ (h >> 16);
    return static_cast<float>(h & 0xFFFFFFu) / static_cast<float>(0xFFFFFFu);
}

float smoothNoise2D(float x, float y) {
    int x0 = static_cast<int>(std::floor(x));
    int y0 = static_cast<int>(std::floor(y));
    float tx = x - static_cast<float>(x0);
    float ty = y - static_cast<float>(y0);
    float sx = tx * tx * (3.0f - 2.0f * tx);
    float sy = ty * ty * (3.0f - 2.0f * ty);
    float n00 = hashF(x0, y0);
    float n10 = hashF(x0 + 1, y0);
    float n01 = hashF(x0, y0 + 1);
    float n11 = hashF(x0 + 1, y0 + 1);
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
        sum += amplitude * smoothNoise2D(x * frequency, y * frequency);
        total += amplitude;
        amplitude *= 0.5f;
        frequency *= 2.0f;
    }
    return sum / total;  // [0, 1]
}

// A level lowland river in a broad, gentle valley. It winds right across the
// map, so it has no visible start or end, and passes well clear of the origin.
struct River {
    // Where the game floods low ground to.
    static constexpr float kLevel = HeightmapFlood::kWaterThreshold, kDeepest = HeightmapFlood::kWaterMaxDepth - 0.05f;
    glm::vec2 along{1.0f, 0.0f};
    float offset = 0.0f;
    glm::vec2 phase{0.0f};

    float centre(float u) const {
        return offset + 7.0f * std::sin(u / 21.0f + phase.x) + 3.0f * std::sin(u / 9.5f + phase.y);
    }
    // Distance from the middle of the stream, near enough; u is how far along.
    float distance(glm::vec2 p, float& u) const {
        u = glm::dot(p, along);
        const float slope = centre(u + 0.5f) - centre(u - 0.5f);
        return std::abs(glm::dot(p, glm::vec2(-along.y, along.x)) - centre(u)) / std::sqrt(1.0f + slope * slope);
    }
    // The highest the ground may stand this far from the stream.
    float ceiling(float distance, float u) const {
        const float half = 4.2f + 1.3f * std::sin(u / 13.0f + phase.y * 2.0f);
        // Shallow stretches between pools, where a tank can cross.
        const float depth = kDeepest * (0.62f + 0.38f * std::sin(u / 11.0f + phase.x * 3.0f));
        if (distance < half) {
            const float t = distance / half;
            return kLevel - depth * (1.0f - t * t);
        }
        // Low banks and a flat margin, then the side of the valley.
        const float past = distance - half;
        return kLevel + 0.45f * (1.0f - std::exp(-past / 1.6f)) + 0.27f * (std::sqrt(past * past + 81.0f) - 9.0f);
    }
};

float smoothMin(float a, float b, float width) {
    const float h = glm::clamp(0.5f + 0.5f * (b - a) / width, 0.0f, 1.0f);
    return glm::mix(b, a, h) - width * h * (1.0f - h);
}

}  // namespace

HeightmapGenerator::Heightmap HeightmapGenerator::generateHills(int resolution, float worldSize,
                                                                 float amplitude, uint32_t seed) {
    std::mt19937 rng(seed);
    std::uniform_real_distribution<float> freqDist(0.04f, 0.18f);
    std::uniform_real_distribution<float> phaseDist(0.0f, 6.2831853f);
    std::uniform_real_distribution<float> offsetDist(0.0f, 1000.0f);

    // Base gentle rolling hills -- same two-sine shape as the original
    // generator. This alone still covers most of the map (including the
    // area around the tank spawn), with raised and carved features layered
    // on top farther out.
    float freqX1 = freqDist(rng), freqZ1 = freqDist(rng);
    float phaseX1 = phaseDist(rng), phaseZ1 = phaseDist(rng);
    float freqX2 = freqDist(rng), freqZ2 = freqDist(rng);
    float phaseX2 = phaseDist(rng), phaseZ2 = phaseDist(rng);

    // Plateau field: a broad, low-frequency noise used as a mask -- above
    // plateauMaskThreshold it ramps a raised region up to a near-flat top
    // (compressed rather than hard-clamped, so the top still has a little
    // texture instead of reading as a perfectly flat table).
    float plateauFreq = 0.02f;
    float plateauOffsetX = offsetDist(rng);
    float plateauOffsetY = offsetDist(rng);

    // One or two isolated mountain masses. Keeping these as explicit,
    // seeded features lets the rest of the field sit lower without losing
    // a strong skyline. Centres stay away from the spawn and map edge so
    // each peak has room for a broad, naturally traversable base.
    struct Peak {
        glm::vec2 center;
        float radius;
        float height;
        glm::vec2 noiseOffset;
    };
    std::uniform_int_distribution<int> peakCountDist(1, 2);
    std::uniform_real_distribution<float> peakPositionDist(-worldSize * 0.34f,
                                                            worldSize * 0.34f);
    std::uniform_real_distribution<float> peakRadiusDist(worldSize * 0.09f,
                                                          worldSize * 0.14f);
    std::uniform_real_distribution<float> peakHeightDist(amplitude * 1.55f,
                                                          amplitude * 2.05f);
    std::vector<Peak> peaks;
    int peakCount = peakCountDist(rng);
    for (int p = 0; p < peakCount; ++p) {
        glm::vec2 center(0.0f);
        for (int attempt = 0; attempt < 32; ++attempt) {
            center = {peakPositionDist(rng), peakPositionDist(rng)};
            bool clearOfSpawn = glm::length(center) > worldSize * 0.18f;
            bool clearOfOtherPeaks = true;
            for (const Peak& other : peaks) {
                clearOfOtherPeaks &= glm::length(center - other.center) > worldSize * 0.22f;
            }
            if (clearOfSpawn && clearOfOtherPeaks) break;
        }
        peaks.push_back({center, peakRadiusDist(rng), peakHeightDist(rng),
                         glm::vec2(offsetDist(rng), offsetDist(rng))});
    }

    Heightmap map;
    map.resolution = resolution;
    map.worldSize = worldSize;
    map.heights.resize(static_cast<size_t>(resolution) * resolution);

    // Pass 1: base terrain (rolling hills + plateau + peaks), no river yet -- the
    // river trace below needs a complete height field to walk downhill
    // across, and "below the halfway point" needs the base terrain's own
    // actual min/max, so this has to be a separate pass rather than folded
    // into the same per-cell loop the original single-pass generator used.
    for (int j = 0; j < resolution; ++j) {
        for (int i = 0; i < resolution; ++i) {
            float x = (static_cast<float>(i) / (resolution - 1) - 0.5f) * worldSize;
            float z = (static_cast<float>(j) / (resolution - 1) - 0.5f) * worldSize;

            // Bent first: straight waves make an egg box, with its hollows in rows.
            const float bx = x + 34.0f * (fbm(x * 0.021f + plateauOffsetY, z * 0.021f + 11.3f, 2) - 0.5f);
            const float bz = z + 34.0f * (fbm(x * 0.021f + 47.9f, z * 0.021f + plateauOffsetX, 2) - 0.5f);
            const float swell = 0.55f + 0.9f * fbm(x * 0.016f + 5.7f, z * 0.016f + plateauOffsetY, 2);
            float baseHills = swell * (amplitude * 0.6f * std::sin(bx * freqX1 + phaseX1) *
                                           std::cos(bz * freqZ1 + phaseZ1) +
                                       amplitude * 0.4f * std::sin(bx * freqX2 + phaseX2) *
                                           std::sin(bz * freqZ2 + phaseZ2));

            // Ramps 0 near the tank's spawn (world origin) up to 1 by
            // ~22 units out, so the plateau never appears right at spawn
            // (a cliff edge there would look broken and could strand the
            // tank) -- everywhere else gets the full effect.
            float distFromSpawn = std::sqrt(x * x + z * z);
            float featureStrength = glm::clamp((distFromSpawn - 12.0f) / 10.0f, 0.0f, 1.0f);

            float plateauNoise =
                fbm(x * plateauFreq + plateauOffsetX, z * plateauFreq + plateauOffsetY, 3);
            float plateauMaskThreshold = 0.58f;
            float plateauMask =
                glm::smoothstep(plateauMaskThreshold, plateauMaskThreshold + 0.32f, plateauNoise);
            // Raw (uncompressed) height the plateau would reach at full
            // mask strength; compressed above flatCap so the interior
            // reads as a near-flat tabletop instead of just another hill.
            float plateauRaw = amplitude * 0.82f;
            float flatCap = amplitude * 0.72f;
            float plateauHeight =
                plateauRaw > flatCap ? flatCap + (plateauRaw - flatCap) * 0.1f : plateauRaw;
            float plateau = plateauMask * plateauHeight * featureStrength;

            float peakHeight = 0.0f;
            for (const Peak& peak : peaks) {
                float distance = glm::length(glm::vec2(x, z) - peak.center);
                float peakMask = 1.0f - glm::smoothstep(0.0f, peak.radius, distance);
                // Low-frequency modulation prevents a perfectly radial
                // cone while preserving one clear summit per peak mass.
                float irregularity =
                    0.86f + 0.22f * fbm(x * 0.035f + peak.noiseOffset.x,
                                        z * 0.035f + peak.noiseOffset.y, 3);
                peakHeight += peak.height * peakMask * peakMask * irregularity;
            }

            // Lower the dominant terrain level slightly. Peaks are added
            // after the bias so their summits remain distinctly higher
            // than the old broad plateau-dominated skyline.
            constexpr float kAverageHeightBias = -0.4f;
            map.heights[static_cast<size_t>(j) * resolution + i] =
                baseHills + plateau + peakHeight + kAverageHeightBias;
        }
    }

    // Pass 2: folds in the ground that a tank can use for cover.
    const float spacing = worldSize / static_cast<float>(resolution - 1);
    std::vector<float> relief(map.heights.size(), 0.0f);
    if (resolution >= 3) {
        relief = GroundRelief::offsets(map.heights, resolution, spacing, worldSize * 0.5f, seed,
                                                  {1.0f, /*clearRadius=*/7.0f});
        for (size_t i = 0; i < relief.size(); ++i) map.heights[i] += relief[i];
    }

    // Pass 3: a river along whichever of a handful of courses lies lowest, so
    // that it follows the ground instead of cutting through the hills.
    std::uniform_real_distribution<float> awayDist(worldSize * 0.16f, worldSize * 0.30f);
    River river;
    float lowest = std::numeric_limits<float>::max();
    for (int candidate = 0; candidate < 32; ++candidate) {
        const float angle = phaseDist(rng);
        River course{{std::cos(angle), std::sin(angle)}, awayDist(rng), {phaseDist(rng), phaseDist(rng)}};
        float cost = 0.0f;
        for (float u = -worldSize * 0.7f; u <= worldSize * 0.7f; u += worldSize / 60.0f) {
            const glm::vec2 p = course.along * u + glm::vec2(-course.along.y, course.along.x) * course.centre(u);
            const glm::vec2 grid = (p / worldSize + 0.5f) * static_cast<float>(resolution - 1);
            if (std::min(grid.x, grid.y) < 0.0f || std::max(grid.x, grid.y) > static_cast<float>(resolution - 1)) continue;
            const float above = std::max(map.at(int(grid.x), int(grid.y)) - River::kLevel, 0.0f);
            cost += above * above;
        }
        if (cost < lowest) lowest = cost, river = course;
    }
    for (int j = 0; j < resolution; ++j)
        for (int i = 0; i < resolution; ++i) {
            const glm::vec2 p((static_cast<float>(i) / (resolution - 1) - 0.5f) * worldSize,
                              (static_cast<float>(j) / (resolution - 1) - 0.5f) * worldSize);
            float& height = map.heights[static_cast<size_t>(j) * resolution + i];
            float u;
            const float distance = river.distance(p, u);
            // The valley's sides are as uneven as the hills they are cut from.
            const float away = glm::smoothstep(8.0f, 24.0f, distance);
            const float uneven = fbm(p.x * 0.055f + river.phase.x, p.y * 0.055f + river.phase.y, 3) - 0.5f;
            const float side = river.ceiling(distance * (1.0f + 0.9f * away * uneven), u) +
                               away * (relief[static_cast<size_t>(j) * resolution + i] + 1.6f * uneven);
            height = smoothMin(height, side, 0.01f + 1.6f * glm::smoothstep(5.0f, 20.0f, distance));
            // Away from the river only a few hollows hold a pond.
            // None is cut off by the edge of the map, where only the river goes on.
            const float inside = worldSize * 0.5f - std::max(std::abs(p.x), std::abs(p.y));
            const float dry = glm::smoothstep(9.0f, 16.0f, distance) *
                              (1.0f - glm::smoothstep(4.0f, 14.0f, inside) * glm::smoothstep(0.56f, 0.64f, fbm(p.x * 0.03f + river.phase.y, p.y * 0.03f + 3.1f, 2)));
            const float floor = River::kLevel + 0.6f;
            if (height < floor) height = glm::mix(height, floor - 0.45f * (1.0f - std::exp((height - floor) / 0.45f)), dry);
            // Nothing lies deeper than the river, so every pool that meets it
            // floods to the same level.
            const float shelf = River::kLevel - 0.5f, room = River::kDeepest - 0.5f;
            if (height < shelf) height = shelf - room * (1.0f - std::exp((height - shelf) / room));
        }

    return map;
}
