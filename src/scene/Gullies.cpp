#include "Gullies.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <queue>
#include <stdexcept>
#include <utility>
#include <vector>

namespace Gullies {
namespace {
constexpr int kPasses = 14;
constexpr float kRate = .055f;     // of the drop to the next point, per pass, for each metre of root area
constexpr float kStarts = 45;      // square metres that must drain through a point before it is cut
constexpr float kSteepest = .38f;
constexpr float kCreep = .16f;

float unit(int x, int z, uint32_t seed) {
    uint32_t h = uint32_t(x) * 374761393u + uint32_t(z) * 668265263u + seed * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return float((h ^ (h >> 16)) & 0xffffffu) / float(0xffffffu);
}
float noise(glm::vec2 p, uint32_t seed) {
    const glm::vec2 cell = glm::floor(p);
    glm::vec2 t = p - cell;
    t = t * t * (3.0f - 2.0f * t);
    const int x = int(cell.x), z = int(cell.y);
    return glm::mix(glm::mix(unit(x, z, seed), unit(x + 1, z, seed), t.x),
                    glm::mix(unit(x, z + 1, seed), unit(x + 1, z + 1, seed), t.x), t.y);
}
}  // namespace

void validate(const Settings& s) {
    if (!std::isfinite(s.strength) || s.strength < 0 || s.strength > 4 || !std::isfinite(s.deepest) || s.deepest < 0 ||
        s.deepest > 100 || !std::isfinite(s.creep) || s.creep < 0 || s.creep > 1.5f)
        throw std::invalid_argument("invalid gully settings");
}

Result apply(MacroTerrain::Fields& f, uint32_t seed, const MacroTerrain::River* river, const Settings& s) {
    const auto started = std::chrono::steady_clock::now();
    validate(s);
    const int n = f.heightmap.resolution;
    const size_t count = size_t(n) * n;
    if (n < 3 || f.heightmap.heights.size() != count || f.soil.size() != count || f.bedrock.size() != count ||
        !std::isfinite(f.spacing) || f.spacing <= 0)
        throw std::invalid_argument("invalid gully domain");
    Result result;
    if (s.strength == 0 || s.deepest == 0) return result;
    const std::vector<float> before = f.heightmap.heights;
    std::vector<float> height = before, hold(count, 0), wander(count);
    const float middle = (n - 1) * .5f;
    for (int z = 0; z < n; ++z)
        for (int x = 0; x < n; ++x) {
            const size_t i = size_t(z) * n + x;
            const glm::vec2 p = (glm::vec2(x, z) - middle) * f.spacing;
            // Uneven ground, seen only by the water choosing its way: on an even
            // slope every gully would run straight down the grid.
            wander[i] = 1.1f * noise(p / 9.0f, seed ^ 0x71u) + .5f * noise(p / 3.7f, seed ^ 0x72u) + .2f * noise(p / 1.6f, seed ^ 0x73u);
            if (!river) continue;
            const auto place = river->at(p);
            hold[i] = 1 - glm::smoothstep(1.0f, 7.0f, place.distance - place.half);
        }
    std::vector<int> next(count), order, rank(count);
    std::vector<char> seen(count);
    std::vector<float> area(count), scratch(count), level(count);
    using Entry = std::pair<float, int>;
    // Every point drains to the edge by the lowest way out. level is how high
    // water must stand to leave; order lists every point after those below it.
    auto flood = [&](float uneven) {
        std::fill(next.begin(), next.end(), -1);
        std::fill(seen.begin(), seen.end(), 0);
        order.clear();
        std::vector<Entry> storage;
        storage.reserve(count / 4);
        std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> open(std::greater<Entry>(), std::move(storage));
        auto route = [&](size_t i) { return height[i] + wander[i] * uneven; };
        for (int i = 0; i < int(count); ++i)
            if (i % n == 0 || i % n == n - 1 || i / n == 0 || i / n == n - 1) open.push({route(i), i}), seen[i] = 1;
        while (!open.empty()) {
            const auto [at, i] = open.top();
            open.pop();
            level[i] = at;
            rank[i] = int(order.size());
            order.push_back(i);
            for (int dz = -1; dz <= 1; ++dz)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int x = i % n + dx, z = i / n + dz;
                    if (x < 0 || z < 0 || x >= n || z >= n || seen[size_t(z) * n + x]) continue;
                    const int j = z * n + x;
                    seen[j] = 1;
                    next[j] = i;
                    open.push({std::max(at, route(j)), j});
                }
        }
    };
    // Leave lakes be, and enough of their rims that none is let out.
    {
        constexpr float kLake = 60, kDeep = .08f, kReach = 7;
        flood(0);
        std::vector<float> away(count, kReach);
        std::vector<int> pool;
        std::fill(seen.begin(), seen.end(), 0);
        for (int first = 0; first < int(count); ++first) {
            if (seen[first] || level[first] - height[first] < kDeep) continue;
            pool.assign(1, first);
            seen[first] = 1;
            for (size_t k = 0; k < pool.size(); ++k) // never at the edge, which always drains
                for (const int j : {pool[k] - 1, pool[k] + 1, pool[k] - n, pool[k] + n})
                    if (!seen[j] && level[j] - height[j] >= kDeep) seen[j] = 1, pool.push_back(j);
            if (pool.size() * f.spacing * f.spacing >= kLake)
                for (const int i : pool) away[i] = 0;
        }
        const float diagonal = f.spacing * 1.41421356f;
        for (int way = 0; way < 2; ++way)
            for (int k = 0; k < int(count); ++k) {
                const int i = way ? int(count) - 1 - k : k, x = i % n, z = i / n, back = way ? 1 : -1;
                auto nearer = [&](int dx, int dz, float step) {
                    if (x + dx < 0 || x + dx >= n || z + dz < 0 || z + dz >= n) return;
                    away[i] = std::min(away[i], away[size_t(z + dz) * n + x + dx] + step);
                };
                nearer(back, 0, f.spacing);
                nearer(0, back, f.spacing);
                nearer(-1, back, diagonal);
                nearer(1, back, diagonal);
            }
        for (size_t i = 0; i < count; ++i) hold[i] = std::max(hold[i], 1 - glm::smoothstep(2.0f, kReach, away[i]));
    }
    for (int pass = 0; pass < kPasses; ++pass) {
        flood(.55f);
        // Shared among all the points below, by how steeply each lies: sent to
        // one alone, water on an even slope keeps to the lines of the grid.
        auto below = [&](int i, auto&& visit) {
            float total = 0, weights[8];
            int to[8], found = 0;
            for (int dz = -1; dz <= 1; ++dz)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int x = i % n + dx, z = i / n + dz;
                    if ((!dx && !dz) || x < 0 || z < 0 || x >= n || z >= n) continue;
                    const int j = z * n + x;
                    if (rank[j] >= rank[i] || level[j] >= level[i]) continue;
                    const float slope = (level[i] - level[j]) / (dx && dz ? 1.41421356f : 1.0f);
                    total += weights[found] = slope * slope * std::sqrt(slope);
                    to[found++] = j;
                }
            if (total <= 0) {
                if (next[i] >= 0) visit(next[i], 1.0f);
            } else {
                for (int k = 0; k < found; ++k) visit(to[k], weights[k] / total);
            }
        };
        std::fill(area.begin(), area.end(), f.spacing * f.spacing);
        for (size_t k = count; k-- > 0;) below(order[k], [&](int j, float share) { area[j] += area[order[k]] * share; });
        // Downstream first, so that a cut works its way up in one pass.
        for (const int i : order) {
            float target = 0;
            bool leaves = false;
            below(i, [&](int j, float share) { target += share * height[j], leaves = true; });
            if (!leaves || height[i] <= target) continue;
            const float cut = s.strength * kRate * std::sqrt(std::max(area[i] - kStarts, 0.0f)) / f.spacing * (1 - hold[i]);
            height[i] = std::max((height[i] + cut * target) / (1 + cut), before[i] - s.deepest);
        }
        // Sides slump until a tank could climb them, except where the ground was
        // already steeper than that.
        for (int way = 0; way < 2; ++way)
            for (int k = 0; k < int(count); ++k) {
                const int i = way ? int(count) - 1 - k : k, x = i % n, z = i / n, back = way ? 1 : -1;
                auto slump = [&](int dx, int dz, float step) {
                    if (x + dx < 0 || x + dx >= n || z + dz < 0 || z + dz >= n) return;
                    const int j = (z + dz) * n + x + dx;
                    // Never deeper than the gullies, or a whole hillside would go.
                    const float limit = std::max(height[j] + std::max(kSteepest * step, before[i] - before[j]), before[i] - s.deepest);
                    if (height[i] > limit) height[i] += (limit - height[i]) * (1 - hold[i]);
                };
                slump(back, 0, f.spacing);
                slump(0, back, f.spacing);
                slump(-1, back, f.spacing * 1.41421356f);
                slump(1, back, f.spacing * 1.41421356f);
            }
        for (int smooth = 0; smooth < 2; ++smooth) {
            scratch = height;
            for (int z = 1; z < n - 1; ++z)
                for (int x = 1; x < n - 1; ++x) {
                    const size_t i = size_t(z) * n + x;
                    // Only what has been cut creeps; the rest keeps its shape.
                    auto change = [&](size_t k) { return scratch[k] - before[k]; };
                    const float around = (change(i - 1) + change(i + 1) + change(i - n) + change(i + n)) * .25f;
                    height[i] = before[i] + glm::mix(change(i), around, std::min(4 * kCreep * s.creep, 1.0f) * (1 - hold[i]));
                }
        }
    }
    for (size_t i = 0; i < count; ++i) {
        const float cut = std::max(before[i] - height[i], 0.0f);
        // Grown over long since: the soil follows the ground down.
        f.bedrock[i] -= cut;
        f.heightmap.heights[i] = f.bedrock[i] + f.soil[i];
        result.removedVolume += double(cut) * f.spacing * f.spacing;
    }
    result.elapsedMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    return result;
}
}  // namespace Gullies
