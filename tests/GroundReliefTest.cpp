#include "scene/GroundRelief.h"
#include "scene/HeightmapFlood.h"
#include "scene/TerrainGenerator.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {
void require(bool ok, const char* what) {
    if (ok) return;
    std::fprintf(stderr, "FAILED: %s\n", what);
    std::exit(1);
}
}  // namespace

int main() {
    // Relief on level ground: repeatable, bounded, gentle and gone at the edge.
    constexpr int n = 361;
    constexpr float half = 90.0f, spacing = 2 * half / (n - 1);
    const std::vector<float> level(size_t(n) * n, 3.0f);
    const auto relief = GroundRelief::offsets(level, n, spacing, half, 7331, {1.0f, 7.0f});
    require(relief == GroundRelief::offsets(level, n, spacing, half, 7331, {1.0f, 7.0f}), "relief repeats");
    require(relief != GroundRelief::offsets(level, n, spacing, half, 7332, {1.0f, 7.0f}), "relief depends on the seed");
    float low = 0, high = 0, steepest = 0;
    for (int z = 0; z < n; ++z)
        for (int x = 0; x < n; ++x) {
            const float h = relief[size_t(z) * n + x];
            require(std::isfinite(h), "relief is finite");
            low = std::min(low, h);
            high = std::max(high, h);
            if (x == 0 || z == 0 || x == n - 1 || z == n - 1) require(h == 0, "relief is gone at the edge");
            if (std::hypot(x - n / 2, z - n / 2) * spacing < 7) require(h == 0, "the spawn is left level");
            if (x && z) steepest = std::max(steepest, std::hypot(h - relief[size_t(z) * n + x - 1], h - relief[size_t(z - 1) * n + x]) / spacing);
        }
    require(high > 1.0f && high < 3.0f, "rises hide a hull");
    require(low < -0.1f && low > -0.8f, "hollows stay shallow");
    require(steepest < 0.577f, "a tank can climb all of it");
    for (uint32_t seed : TerrainGenerator::kRegressionSeeds) {
        const auto other = GroundRelief::offsets(level, n, spacing, half, seed);
        for (int z = 1; z < n; ++z)
            for (int x = 1; x < n; ++x) {
                const float h = other[size_t(z) * n + x];
                require(std::hypot(h - other[size_t(z) * n + x - 1], h - other[size_t(z - 1) * n + x]) / spacing < 0.577f,
                        "a tank can climb all of it on every map");
            }
    }
    // The same place has the same height on a finer grid.
    constexpr int fine = 2 * n - 1;
    const auto finer = GroundRelief::offsets(std::vector<float>(size_t(fine) * fine, 3.0f), fine, spacing / 2, half, 7331, {1.0f, 7.0f});
    for (int z = 0; z < n; z += 7)
        for (int x = 0; x < n; x += 7)
            require(std::abs(finer[size_t(2 * z) * fine + 2 * x] - relief[size_t(z) * n + x]) < 0.01f, "relief ignores grid spacing");
    // A valley that drains keeps draining: nothing is built across its floor.
    std::vector<float> valley(level.size());
    for (int z = 0; z < n; ++z)
        for (int x = 0; x < n; ++x) valley[size_t(z) * n + x] = 0.05f * std::abs(x - n / 2) * spacing + 0.01f * z * spacing;
    const auto drained = GroundRelief::offsets(valley, n, spacing, half, 7331, {1.0f, 0, true});
    for (int z = 0; z < n * 9 / 10; ++z) require(std::abs(drained[size_t(z) * n + n / 2]) < 0.01f, "no knoll dams a valley");
    require(*std::max_element(drained.begin(), drained.end()) > 0.8f, "the valley sides still have relief");
    for (float h : GroundRelief::offsets(level, n, spacing, half, 7331, {0.0f})) require(h == 0, "no strength, no relief");

    // The river of a basic map: one stretch of water from edge to edge, clear
    // of the spawn, with no steep banks. It used to be a slot in a hillside.
    for (uint32_t seed : TerrainGenerator::kRegressionSeeds) {
        TerrainGenerator::Settings settings;
        settings.seed = seed;
        settings.resolution = 257;
        const auto map = TerrainGenerator::build(settings);
        const auto& ground = map.surface.heightmap();
        const int m = ground.resolution;
        const float d = ground.worldSize / (m - 1);
        const auto water = HeightmapFlood::compute(ground, HeightmapFlood::kWaterThreshold, HeightmapFlood::kWaterMaxDepth);
        std::vector<int> body(water.submerged.size(), -1);
        bool crosses = false;
        for (int start = 0; start < m * m; ++start) {
            if (!water.submerged[start] || body[start] >= 0) continue;
            std::vector<int> queue{start};
            body[start] = start;
            float reach = 0;
            std::vector<int> edge;
            for (size_t k = 0; k < queue.size(); ++k) {
                const int i = queue[k], x = i % m, z = i / m;
                if (x == 0 || z == 0 || x == m - 1 || z == m - 1) edge.push_back(i);
                for (auto [dx, dz] : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}}) {
                    if (x + dx < 0 || x + dx >= m || z + dz < 0 || z + dz >= m) continue;
                    const int j = i + dz * m + dx;
                    if (water.submerged[j] && body[j] < 0) body[j] = start, queue.push_back(j);
                }
            }
            for (int i : edge) for (int j : edge) reach = std::max(reach, float(std::hypot(i % m - j % m, i / m - j / m)) * d);
            crosses |= reach > 80;
        }
        require(crosses, "a river crosses the map");
        require(map.materials && map.materials->moistureAt(0, 0) == 0, "the spawn is dry");
        // Damp follows the waterline, not the grid: the water's edge is always
        // wet, wherever it crosses the grid.
        for (int z = 1; z < m - 1; ++z)
            for (int x = 1; x < m - 1; ++x) {
                const size_t i = size_t(z) * m + x;
                if (!water.submerged[i] || water.submerged[i + 1]) continue;
                const float t = (water.waterLevel[i] - ground.heights[i]) / (ground.heights[i + 1] - ground.heights[i]);
                require(map.materials->moistureAt((x + t - (m - 1) * 0.5f) * d, (z - (m - 1) * 0.5f) * d) > 0.75f,
                        "the water's edge is damp");
            }
        for (int z = 1; z < m - 1; ++z)
            for (int x = 1; x < m - 1; ++x) {
                const size_t i = size_t(z) * m + x;
                if (!water.submerged[i]) continue;
                require(map.materials->moistureAt((x - (m - 1) * 0.5f) * d, (z - (m - 1) * 0.5f) * d) > 0.999f, "water is wet");
                require(water.waterLevel[i] - ground.heights[i] < 1.0f, "a tank can wade it");
                require(std::hypot(ground.at(x + 1, z) - ground.at(x - 1, z), ground.at(x, z + 1) - ground.at(x, z - 1)) / (2 * d) < 0.577f,
                        "no steep banks");
            }
    }
    std::puts("ground relief and river ok");
}
