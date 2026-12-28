#include "GroundRelief.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <queue>
#include <stdexcept>
#include <utility>

#include <glm/glm.hpp>

namespace GroundRelief {
namespace {
float unit(int x, int z, uint32_t seed) {
    uint32_t h = uint32_t(x) * 374761393u + uint32_t(z) * 668265263u + seed * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return float((h ^ (h >> 16)) & 0xffffffu) / float(0xffffffu);
}
float noise(glm::vec2 p, uint32_t seed) {
    const glm::vec2 cell = glm::floor(p);
    glm::vec2 t = p - cell;
    t = t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
    const int x = int(cell.x), z = int(cell.y);
    return glm::mix(glm::mix(unit(x, z, seed), unit(x + 1, z, seed), t.x),
                    glm::mix(unit(x, z + 1, seed), unit(x + 1, z + 1, seed), t.x), t.y);
}
// The grid lines of value noise show in ground this smooth unless turned.
glm::vec2 turned(glm::vec2 p, float angle) {
    const float c = std::cos(angle), s = std::sin(angle);
    return {p.x * c - p.y * s, p.x * s + p.y * c};
}
// 0 along the lines that drain a fair piece of ground, rising to 1 away from
// them. Every point drains towards the edge by the lowest way out, so this
// includes the outlets of lakes, where a dam does most harm.
std::vector<float> awayFromDrainage(const std::vector<float>& heights, int n, float spacing) {
    constexpr float kArea = 350.0f, kNear = 2.0f, kFar = 7.0f;
    const size_t count = heights.size();
    std::vector<int> next(count, -1), order;
    std::vector<char> seen(count, 0);
    order.reserve(count);
    using Entry = std::pair<float, int>;
    std::priority_queue<Entry, std::vector<Entry>, std::greater<Entry>> open;
    for (int i = 0; i < int(count); ++i)
        if (i % n == 0 || i % n == n - 1 || i / n == 0 || i / n == n - 1) open.push({heights[i], i}), seen[i] = 1;
    while (!open.empty()) {
        const auto [level, i] = open.top();
        open.pop();
        order.push_back(i);
        for (int dz = -1; dz <= 1; ++dz)
            for (int dx = -1; dx <= 1; ++dx) {
                const int x = i % n + dx, z = i / n + dz;
                if (x < 0 || z < 0 || x >= n || z >= n || seen[size_t(z) * n + x]) continue;
                const int j = z * n + x;
                seen[j] = 1;
                next[j] = i;
                open.push({std::max(level, heights[j]), j});
            }
    }
    std::vector<float> area(count, spacing * spacing), away(count, kFar);
    for (size_t k = count; k-- > 0;) {
        const int i = order[k];
        if (next[i] >= 0) area[next[i]] += area[i];
        if (area[i] > kArea) away[i] = 0;
    }
    const float diagonal = spacing * std::sqrt(2.0f);
    for (int pass = 0; pass < 2; ++pass)
        for (int k = 0; k < int(count); ++k) {
            const int i = pass ? int(count) - 1 - k : k, x = i % n, z = i / n, back = pass ? 1 : -1;
            auto nearer = [&](int dx, int dz, float step) {
                if (x + dx < 0 || x + dx >= n || z + dz < 0 || z + dz >= n) return;
                away[i] = std::min(away[i], away[size_t(z + dz) * n + x + dx] + step);
            };
            nearer(back, 0, spacing);
            nearer(0, back, spacing);
            nearer(-1, back, diagonal);
            nearer(1, back, diagonal);
        }
    for (float& a : away) a = glm::smoothstep(kNear, kFar, a);
    return away;
}
}  // namespace

std::vector<float> offsets(const std::vector<float>& heights, int n, float spacing, float playableHalf,
                           uint32_t seed, const Settings& settings) {
    if (n < 3 || heights.size() != size_t(n) * n || !std::isfinite(spacing) || spacing <= 0 ||
        !std::isfinite(playableHalf) || playableHalf <= 0 || !std::isfinite(settings.strength) ||
        settings.strength < 0 || settings.strength > 4 || !std::isfinite(settings.clearRadius))
        throw std::invalid_argument("invalid ground relief domain or settings");
    std::vector<float> result(heights.size(), 0.0f);
    if (settings.strength == 0) return result;
    const std::vector<float> away = settings.keepDrainage ? awayFromDrainage(heights, n, spacing) : std::vector<float>();
    const float angle = unit(3, 7, seed) * 6.2831853f;
    // Slope over a couple of metres, so that single ledges do not count.
    const int reach = std::max(1, int(std::lround(2.0f / spacing)));
    auto at = [&](int x, int z) { return heights[size_t(std::clamp(z, 0, n - 1)) * n + std::clamp(x, 0, n - 1)]; };
    for (int z = 0; z < n; ++z)
        for (int x = 0; x < n; ++x) {
            const glm::vec2 p((x - (n - 1) * 0.5f) * spacing, (z - (n - 1) * 0.5f) * spacing);
            const float inside = playableHalf - std::max(std::abs(p.x), std::abs(p.y));
            float fade = glm::smoothstep(0.0f, 14.0f, inside);
            if (settings.clearRadius > 0)
                fade *= glm::smoothstep(settings.clearRadius, settings.clearRadius + 10.0f, glm::length(p));
            const float slope = std::hypot(at(x + reach, z) - at(x - reach, z), at(x, z + reach) - at(x, z - reach)) /
                                (2.0f * reach * spacing);
            fade *= 1.0f - glm::smoothstep(0.18f, 0.46f, slope);
            if (!away.empty()) fade *= away[size_t(z) * n + x];
            if (fade <= 0.0f) continue;

            const glm::vec2 q = turned(p, angle);
            const glm::vec2 bent = q + 7.0f * (glm::vec2(noise(q / 19.0f, seed ^ 0x51u), noise(q / 19.0f, seed ^ 0x52u)) - 0.5f);
            // Some ground is broken and some is open pasture.
            const float broken = 0.30f + 0.70f * glm::smoothstep(0.32f, 0.62f, noise(q / 41.0f, seed ^ 0x53u));
            // Knolls and shallow hollows.
            const float lumps = 2.0f * noise(bent / 12.5f, seed ^ 0x54u) - 1.0f;
            float change = lumps > 0 ? 1.15f * lumps : 0.45f * lumps;
            // Low scarps: a short rise on one side, then a long fall away
            // behind the crest. They come and go along their length.
            const glm::vec2 frayed = turned(bent, 0.9f) + 4.5f * (glm::vec2(noise(q / 10.0f, seed ^ 0x59u), noise(q / 10.0f, seed ^ 0x5au)) - 0.5f);
            const float line = 2.0f * noise(frayed / glm::vec2(38.0f, 27.0f), seed ^ 0x55u) - 1.0f;
            const float scarp = glm::smoothstep(-0.18f, 0.24f, line) * (1.0f - glm::smoothstep(0.24f, 0.90f, line));
            change += 1.25f * scarp * glm::smoothstep(0.30f, 0.70f, noise(q / 17.0f, seed ^ 0x56u));
            // Breaks of slope: a hillside steepens and eases by turns.
            const float height = heights[size_t(z) * n + x] + 1.2f * noise(q / 21.0f, seed ^ 0x57u);
            change += 0.20f * std::sin(height * 6.2831853f / 2.6f) * glm::smoothstep(0.05f, 0.14f, slope);
            // Small unevenness, so that no slope is quite smooth.
            change += 0.16f * (noise(q / 4.6f, seed ^ 0x58u) - 0.5f);
            result[size_t(z) * n + x] = settings.strength * fade * broken * change;
        }
    // Shave the top off anything steeper than a tank should climb: no point may
    // stand above a cone of this slope rising from any other.
    constexpr float kSteepest = 0.48f;
    const float straight = kSteepest * spacing, diagonal = straight * std::sqrt(2.0f);
    auto lower = [&](int x, int z, int dx, int dz, float rise) {
        if (x + dx < 0 || x + dx >= n || z + dz < 0 || z + dz >= n) return;
        float& height = result[size_t(z) * n + x];
        height = std::min(height, result[size_t(z + dz) * n + x + dx] + rise);
    };
    for (int pass = 0; pass < 2; ++pass)
        for (int k = 0; k < n * n; ++k) {
            const int i = pass ? n * n - 1 - k : k, x = i % n, z = i / n, back = pass ? 1 : -1;
            lower(x, z, back, 0, straight);
            lower(x, z, 0, back, straight);
            lower(x, z, -1, back, diagonal);
            lower(x, z, 1, back, diagonal);
        }
    return result;
}
}  // namespace GroundRelief
