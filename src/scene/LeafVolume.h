#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

#include <glm/glm.hpp>

// Where a tree's leaves are, coarsely: square metres of leaf in each cubic metre,
// in the tree's own space. The camera uses it to stay out of them.
class LeafVolume {
public:
    void addTriangle(glm::vec3 a, glm::vec3 b, glm::vec3 c) {
        const glm::ivec3 cell = cellOf((a + b + c) / 3.0f);
        if (!inside(cell)) return;
        if (cells_.empty()) cells_.resize(size_t(kSize.x) * kSize.y * kSize.z);
        reach_ = std::max(reach_, std::hypot(std::abs(float(cell.x - kSize.x / 2) + 0.5f) + 0.5f, std::abs(float(cell.z - kSize.z / 2) + 0.5f) + 0.5f) * kCell);
        cells_[index(cell)] += 0.5f * glm::length(glm::cross(b - a, c - a)) / (kCell * kCell * kCell);
    }
    float at(glm::vec3 point) const {
        const glm::ivec3 cell = cellOf(point);
        return cells_.empty() || !inside(cell) ? 0.0f : cells_[index(cell)];
    }
    // No leaves are further than this from the trunk.
    float reach() const { return reach_; }

private:
    static constexpr float kCell = 0.25f;
    static constexpr glm::ivec3 kSize{24, 24, 24};  // 6 m wide and tall before scaling
    static glm::ivec3 cellOf(glm::vec3 p) {
        return glm::ivec3(glm::floor(p / kCell)) + glm::ivec3(kSize.x / 2, 0, kSize.z / 2);
    }
    static bool inside(glm::ivec3 c) {
        return c.x >= 0 && c.y >= 0 && c.z >= 0 && c.x < kSize.x && c.y < kSize.y && c.z < kSize.z;
    }
    static size_t index(glm::ivec3 c) { return (size_t(c.y) * kSize.z + c.z) * kSize.x + c.x; }
    std::vector<float> cells_;
    float reach_ = 0;
};
