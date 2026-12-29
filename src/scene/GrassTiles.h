#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

#include <glm/glm.hpp>

// Picks the square tiles of grass worth drawing around the camera, and how many
// blades each needs. grass.vert plants the blades themselves; the density rule
// here must match the one there, which also fades each blade smoothly.
class GrassTiles {
public:
    static constexpr float kTileSize = 2.0f;
    static constexpr int kBladesPerTile = 2100;
    static constexpr float kFullDensityDistance = 5.0f;
    static constexpr float kRange = 48.0f;
    // Beyond this a blade is one triangle instead of three.
    static constexpr float kSimpleDistance = 14.0f;

    struct Tile {
        glm::vec2 corner{0.0f};
        int blades = 0;
        bool simple = false;
    };

    // heightAt(x, z) gives the ground height; worldSize is the terrain's width.
    template <typename HeightAt>
    GrassTiles(float worldSize, HeightAt&& heightAt)
        : side_(static_cast<int>(std::ceil(worldSize / kTileSize))), origin_(-side_ * kTileSize * 0.5f) {
        heights_.resize(static_cast<size_t>(side_) * side_);
        constexpr int kSteps = 4;
        for (int z = 0; z < side_; ++z)
            for (int x = 0; x < side_; ++x) {
                glm::vec2 range(1e9f, -1e9f);
                for (int j = 0; j <= kSteps; ++j)
                    for (int i = 0; i <= kSteps; ++i) {
                        float h = heightAt(origin_ + (x + float(i) / kSteps) * kTileSize,
                                           origin_ + (z + float(j) / kSteps) * kTileSize);
                        range = {std::min(range.x, h), std::max(range.y, h)};
                    }
                heights_[static_cast<size_t>(z) * side_ + x] = range;
            }
    }

    // The share of blades standing at a distance, before each one's own fade.
    static float density(float distance) {
        float thinning = std::min(1.0f, std::pow(kFullDensityDistance / std::max(distance, 0.01f), 1.5f));
        float t = std::clamp((distance - kRange * 0.55f) / (kRange * 0.45f), 0.0f, 1.0f);
        return thinning * (1.0f - t * t * (3.0f - 2.0f * t));
    }

    // Nearest first, so the nearer grass hides what it covers. planes point
    // inwards and are normalised.
    std::vector<Tile> visible(glm::vec3 eye, const std::array<glm::vec4, 6>& planes) const {
        std::vector<std::pair<float, Tile>> found;
        auto cell = [&](float world) { return static_cast<int>(std::floor((world - origin_) / kTileSize)); };
        for (int z = std::max(cell(eye.z - kRange), 0); z <= std::min(cell(eye.z + kRange), side_ - 1); ++z)
            for (int x = std::max(cell(eye.x - kRange), 0); x <= std::min(cell(eye.x + kRange), side_ - 1); ++x) {
                glm::vec2 corner(origin_ + x * kTileSize, origin_ + z * kTileSize);
                glm::vec2 nearest = glm::clamp(glm::vec2(eye.x, eye.z), corner, corner + kTileSize);
                float distance = glm::length(nearest - glm::vec2(eye.x, eye.z));
                int blades = static_cast<int>(std::ceil(density(distance) * kBladesPerTile));
                if (distance >= kRange || blades <= 0) continue;
                glm::vec2 height = heights_[static_cast<size_t>(z) * side_ + x];
                glm::vec3 low(corner.x, height.x, corner.y);
                glm::vec3 high(corner.x + kTileSize, height.y + 0.4f, corner.y + kTileSize);
                glm::vec3 centre = (low + high) * 0.5f;
                float radius = glm::length(high - low) * 0.5f;
                bool inside = std::all_of(planes.begin(), planes.end(), [&](const glm::vec4& plane) {
                    return glm::dot(glm::vec3(plane), centre) + plane.w >= -radius;
                });
                if (inside)
                    found.push_back({distance, {corner, std::min(blades, kBladesPerTile),
                                                distance > kSimpleDistance}});
            }
        std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        std::vector<Tile> tiles;
        tiles.reserve(found.size());
        for (const auto& entry : found) tiles.push_back(entry.second);
        return tiles;
    }

private:
    int side_;
    float origin_;
    std::vector<glm::vec2> heights_;  // lowest and highest ground in each tile
};
