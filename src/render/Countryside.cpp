#include "Countryside.h"

#include "Buildings.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <future>
#include <optional>
#include <random>
#include <unordered_map>

namespace {
constexpr float kPi = 3.14159265f;
const glm::vec2 kFieldSize(62.0f, 44.0f);

float hash(int x, int y, int salt) {
    uint32_t h = uint32_t(x) * 374761393u + uint32_t(y) * 668265263u + uint32_t(salt) * 2147483647u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= h >> 16;
    return float(h & 0xFFFFFFu) / float(0xFFFFFFu);
}

glm::vec2 bend(glm::vec2 p) {
    return 8.0f * glm::sin(glm::vec2(p.y, p.x) * 0.023f + glm::vec2(0.7f, 2.1f));
}

float shiftOf(int row) { return hash(row, 0, 1) * kFieldSize.x; }

// The hedge along the bottom of a field, or up its left side.
std::optional<Countryside::Boundary> boundary(int column, int row, bool upright) {
    const int field = column * 911 + row * 37, id = field * 2 + int(upright);
    if (hash(field, upright ? 2 : 1, 7) <= (upright ? 0.18f : 0.12f)) return {};
    const glm::vec2 corner(column * kFieldSize.x - shiftOf(row), row * kFieldSize.y);
    return Countryside::Boundary{
        corner, corner + (upright ? glm::vec2(0, kFieldSize.y) : glm::vec2(kFieldSize.x, 0)), id,
        upright ? std::nullopt : std::optional(row),
        glm::mix(0.75f, 1.35f, hash(id, 3, 7)), hash(id, 5, 7) * 0.7f + 0.15f,
        glm::mix(glm::vec3(0.052f, 0.092f, 0.020f), glm::vec3(0.066f, 0.108f, 0.022f), hash(id, 9, 7))};
}

// Height of the surrounding ground, found through a grid over its triangles.
class Ground {
public:
    explicit Ground(const TerrainGenerator::MeshData& mesh) : mesh_(mesh) {
        for (uint32_t i = 0; i < mesh.indices.size(); i += 3) {
            glm::vec2 low(1e9f), high(-1e9f);
            for (int k = 0; k < 3; ++k) {
                const glm::vec3& p = mesh.vertices[mesh.indices[i + k]].position;
                low = glm::min(low, {p.x, p.z});
                high = glm::max(high, {p.x, p.z});
            }
            if (std::max({low.x, low.y, -high.x, -high.y}) > Countryside::kFurthest + 20.0f) continue;
            for (int z = cell(low.y); z <= cell(high.y); ++z)
                for (int x = cell(low.x); x <= cell(high.x); ++x) cells_[key(x, z)].push_back(i);
        }
    }
    struct Hit {
        float height;
        glm::vec3 normal;
    };
    std::optional<Hit> at(glm::vec2 p) const {
        auto found = cells_.find(key(cell(p.x), cell(p.y)));
        if (found == cells_.end()) return {};
        for (uint32_t i : found->second) {
            const auto &a = vertex(i), &b = vertex(i + 1), &c = vertex(i + 2);
            glm::vec2 u(b.position.x - a.position.x, b.position.z - a.position.z),
                v(c.position.x - a.position.x, c.position.z - a.position.z), w(p.x - a.position.x, p.y - a.position.z);
            float area = u.x * v.y - u.y * v.x;
            if (std::abs(area) < 1e-9f) continue;
            float s = (w.x * v.y - w.y * v.x) / area, t = (u.x * w.y - u.y * w.x) / area;
            if (s < -1e-4f || t < -1e-4f || s + t > 1.0002f) continue;
            return Hit{a.position.y + s * (b.position.y - a.position.y) + t * (c.position.y - a.position.y),
                       glm::normalize(a.normal * (1 - s - t) + b.normal * s + c.normal * t)};
        }
        return {};
    }

private:
    static int cell(float v) { return int(std::floor(v / 8.0f)); }
    static int64_t key(int x, int z) { return (int64_t(x) << 32) ^ uint32_t(z); }
    const TerrainGenerator::MeshVertex& vertex(uint32_t i) const { return mesh_.vertices[mesh_.indices[i]]; }
    const TerrainGenerator::MeshData& mesh_;
    std::unordered_map<int64_t, std::vector<uint32_t>> cells_;
};

// How near a tank can get, in four steps. The play area ends a little inside
// the map, so this is measured from the map's edge.
int detailAt(glm::vec3 p, float halfMap) {
    float distance = glm::length(glm::max(glm::vec2(std::abs(p.x), std::abs(p.z)) - halfMap, 0.0f));
    return distance < 34.0f ? 0 : distance < 75.0f ? 1 : distance < 140.0f ? 2 : 3;
}

// A crown, a clump of hedge or a block of building, for the shade it casts.
struct Caster {
    glm::vec3 center, radii, along;
    float foot;  // height of the ground it stands on
    bool block = false;
};

// A straight stretch of bare ground: a lane, or a yard if it is short and wide.
struct Track {
    glm::vec2 from, to;
    float halfWidth;
    float distance(glm::vec2 p) const {
        const glm::vec2 way = to - from;
        const float t = glm::clamp(glm::dot(p - from, way) / std::max(glm::dot(way, way), 1e-6f), 0.0f, 1.0f);
        return glm::distance(p, from + way * t);
    }
};

// Marks where each caster stands between the ground and the sun.
std::vector<uint8_t> bakeShade(const Ground& ground, const std::vector<Caster>& casters,
                               const std::vector<Track>& tracks, glm::vec3 sunlight) {
    using namespace Countryside;
    constexpr float kTexel = kShadeWidth / kShadeSide, kStep = 4.0f;
    constexpr int kHeights = int(kShadeWidth / kStep) + 2;
    // Rows are shared out between threads; each writes only its own.
    auto share = [](int rows, auto&& work) {
        constexpr int kThreads = 8;
        std::vector<std::future<void>> jobs;
        for (int i = 0; i < kThreads; ++i)
            jobs.push_back(std::async(std::launch::async, work, rows * i / kThreads, rows * (i + 1) / kThreads));
        for (auto& job : jobs) job.get();
    };
    // Heights on a coarser grid.
    constexpr float kNoGround = -1e9f;
    std::vector<float> heights(size_t(kHeights) * kHeights);
    share(kHeights, [&](int first, int end) {
        for (int z = first; z < end; ++z)
            for (int x = 0; x < kHeights; ++x) {
                auto hit = ground.at(glm::vec2(x, z) * kStep - kShadeWidth * 0.5f);
                heights[size_t(z) * kHeights + x] = hit ? hit->height : kNoGround;
            }
    });
    auto corner = [&](int x, int z, float otherwise) {
        const float h = heights[size_t(z) * kHeights + x];
        return h == kNoGround ? otherwise : h;
    };
    std::vector<uint8_t> shade(size_t(kShadeSide) * kShadeSide * 4, 255);
    const glm::vec3 toSun = -glm::normalize(sunlight);
    const glm::vec2 slide = -glm::vec2(toSun.x, toSun.z) / toSun.y;  // shadow moved per unit of height
    share(kShadeSide, [&](int firstRow, int endRow) {
        for (const Caster& caster : casters) {
            const glm::vec2 stand(caster.center.x, caster.center.z);
            const float reach = std::max(caster.radii.x, caster.radii.z) * 1.6f;
            // A little further than on level ground, for land that falls away.
            const glm::vec2 tip = stand + slide * (caster.center.y + caster.radii.y - caster.foot + 2.0f);
            auto cell = [&](float v) { return std::clamp(int((v + kShadeWidth * 0.5f) / kTexel), 1, kShadeSide - 2); };
            const glm::ivec2 low(cell(std::min(stand.x, tip.x) - reach), cell(std::min(stand.y, tip.y) - reach));
            const glm::ivec2 high(cell(std::max(stand.x, tip.x) + reach), cell(std::max(stand.y, tip.y) + reach));
            if (high.y < firstRow || low.y >= endRow) continue;
            const glm::vec3 across(-caster.along.z, 0.0f, caster.along.x);
            auto scaled = [&](glm::vec3 v) {
                return glm::vec3(glm::dot(v, caster.along), v.y, glm::dot(v, across)) / caster.radii;
            };
            const glm::vec3 ray = scaled(toSun);
            for (int z = std::max(low.y, firstRow); z <= std::min(high.y, endRow - 1); ++z)
                for (int x = low.x; x <= high.x; ++x) {
                    const glm::vec2 p((x + 0.5f) * kTexel, (z + 0.5f) * kTexel), g = p / kStep;
                    const int gx = int(g.x), gz = int(g.y);
                    const float s = g.x - gx, t = g.y - gz;
                    const float height = glm::mix(glm::mix(corner(gx, gz, caster.foot), corner(gx + 1, gz, caster.foot), s),
                                                  glm::mix(corner(gx, gz + 1, caster.foot), corner(gx + 1, gz + 1, caster.foot), s), t);
                    const glm::vec3 from = scaled(glm::vec3(p.x - kShadeWidth * 0.5f, height, p.y - kShadeWidth * 0.5f) - caster.center);
                    uint8_t* texel = &shade[(size_t(z) * kShadeSide + x) * 4];
                    // How near the way to the sun passes to the middle of the crown.
                    const float along = -glm::dot(from, ray) / glm::dot(ray, ray);
                    if (caster.block) {
                        const glm::vec3 a = (-1.0f - from) / ray, b = (1.0f - from) / ray, in = glm::min(a, b), out = glm::max(a, b);
                        if (std::min({out.x, out.y, out.z}) > std::max({in.x, in.y, in.z, 0.0f})) texel[0] = std::min<uint8_t>(texel[0], 30);
                    } else if (along > 0.0f) {
                        const float light = 0.12f + 0.88f * glm::smoothstep(0.62f, 1.18f, glm::length(from + ray * along));
                        texel[0] = std::min(texel[0], uint8_t(light * 255.0f));
                    }
                    const float sky = 0.45f + 0.55f * glm::smoothstep(0.55f, 1.6f, glm::length(glm::vec2(from.x, from.z)));
                    texel[1] = std::min(texel[1], uint8_t(sky * 255.0f));
                }
        }
    });
    for (const Track& track : tracks) {
        auto cell = [&](float v) { return std::clamp(int((v + kShadeWidth * 0.5f) / kTexel), 1, kShadeSide - 2); };
        const float reach = track.halfWidth * 1.5f + 1.0f;
        for (int z = cell(std::min(track.from.y, track.to.y) - reach); z <= cell(std::max(track.from.y, track.to.y) + reach); ++z)
            for (int x = cell(std::min(track.from.x, track.to.x) - reach); x <= cell(std::max(track.from.x, track.to.x) + reach); ++x) {
                const glm::vec2 p = glm::vec2(x + 0.5f, z + 0.5f) * kTexel - kShadeWidth * 0.5f;
                const float ragged = 0.8f + 0.4f * hash(x / 3, z / 3, 13);
                const float worn = 1.0f - glm::smoothstep(0.7f, 1.3f, track.distance(p) / (track.halfWidth * ragged));
                uint8_t& texel = shade[(size_t(z) * kShadeSide + x) * 4 + 2];
                texel = std::min(texel, uint8_t(255.0f * (1.0f - worn)));
            }
    }
    return shade;
}

struct Planter {
    float halfMap;
    std::vector<Caster> casters;
    std::array<Mesh::Geometry, Countryside::kSectors * 2> parts;
    std::mt19937 rng;

    float between(float low, float high) { return std::uniform_real_distribution<float>(low, high)(rng); }
    Mesh::Geometry& partAt(glm::vec3 p) {
        int sector = int((std::atan2(p.z, p.x) / (2.0f * kPi) + 0.5f) * Countryside::kSectors);
        sector = std::clamp(sector, 0, Countryside::kSectors - 1);
        return parts[size_t(sector * 2 + (std::hypot(p.x, p.z) > 190.0f))];
    }
    static uint32_t add(Mesh::Geometry& mesh, glm::vec3 p, glm::vec3 n, glm::vec3 color, float open, float thin) {
        mesh.vertices.push_back({p, glm::normalize(n), color, {glm::clamp(open, 0.0f, 1.0f), thin}});
        return uint32_t(mesh.vertices.size() - 1);
    }

    // Foliage: a dark body with ragged sprays of leaves standing off it. Sprays
    // face outwards only, since the far side of a crown is never seen.
    void mass(Mesh::Geometry& mesh, glm::vec3 center, glm::vec3 radii, glm::vec3 color, int sprays, float size,
              float lowestY, float baseOpen, bool fine, glm::vec3 along = {1.0f, 0.0f, 0.0f}) {
        // radii.x runs along the given level direction. Far off, everything is
        // built from fewer pieces.
        const int kSides = fine ? 6 : 5, kRings = fine ? 3 : 2;
        const glm::vec3 across(-along.z, 0.0f, along.x);
        auto turned = [&](glm::vec3 v) { return along * v.x + glm::vec3(0.0f, v.y, 0.0f) + across * v.z; };
        uint32_t first = uint32_t(mesh.vertices.size());
        const float turn = between(0.0f, kPi);
        // Boughs swell and dip, so the outline is not a ball.
        const float spin = between(0.0f, 2.0f * kPi);
        auto swell = [spin](float angle, float y) {
            return 0.94f + 0.15f * std::sin(angle * 3.0f + spin) * std::cos(y * 5.0f + spin) +
                   0.11f * std::sin(angle * 2.0f - spin * 3.0f + y * 3.0f);
        };
        for (int ring = 0; ring <= kRings; ++ring) {
            float v = 0.12f + (kPi * 0.80f) * ring / kRings;
            for (int i = 0; i < kSides; ++i) {
                float u = turn + 2.0f * kPi * i / kSides;
                glm::vec3 n(std::sin(v) * std::cos(u), std::cos(v), std::sin(v) * std::sin(u));
                add(mesh, center + turned(n * radii * swell(u, n.y) * 0.86f), turned(n / radii), color * 0.62f, baseOpen * (0.22f + 0.40f * std::max(n.y, 0.0f)), 0.0f);
            }
        }
        for (int ring = 0; ring < kRings; ++ring)
            for (int i = 0; i < kSides; ++i) {
                uint32_t a = first + ring * kSides + i, c = first + ring * kSides + (i + 1) % kSides;
                mesh.indices.insert(mesh.indices.end(), {a, c, a + kSides, c, c + kSides, a + kSides});
            }
        for (uint32_t i = 1; i + 1 < uint32_t(kSides); ++i)
            mesh.indices.insert(mesh.indices.end(), {first, first + i + 1, first + i});

        for (int i = 0; i < sprays; ++i) {
            float y = glm::mix(lowestY, 1.0f, (i + 0.5f) / sprays), angle = spin + i * 2.39996f + between(-0.3f, 0.3f);
            float r = std::sqrt(std::max(1.0f - y * y, 0.0f));
            glm::vec3 n(r * std::cos(angle), y, r * std::sin(angle));
            glm::vec3 at = center + turned(n * radii * swell(angle, y) * between(0.88f, 1.06f));
            n = glm::normalize(turned(n / radii));
            glm::vec3 face = glm::normalize(n + glm::vec3(between(-1, 1), between(-0.4f, 1.0f), between(-1, 1)) * 0.55f);
            glm::vec3 side = glm::normalize(glm::cross(std::abs(face.y) < 0.9f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0), face));
            glm::vec3 up = glm::cross(face, side);
            float a = between(0.0f, 2.0f * kPi), s = size * between(0.7f, 1.3f);
            glm::vec3 p = (side * std::cos(a) + up * std::sin(a)) * s, q = (up * std::cos(a) - side * std::sin(a)) * s;
            float open = baseOpen * (0.42f + 0.48f * std::max(n.y, 0.0f) + between(-0.12f, 0.16f));
            glm::vec3 tone = color * between(0.80f, 1.25f), light = glm::normalize(n + face * 0.45f);
            if (!fine) {
                uint32_t e[4];
                for (int k = 0; k < 4; ++k) {
                    float t = k * kPi / 2.0f, reach = k % 2 ? between(0.6f, 0.8f) : between(0.9f, 1.25f);
                    e[k] = add(mesh, at + (p * std::cos(t) + q * std::sin(t)) * reach, light, tone, open, 0.45f);
                }
                mesh.indices.insert(mesh.indices.end(), {e[0], e[1], e[2], e[0], e[2], e[3]});
                continue;
            }
            // A bent, uneven star of three points.
            uint32_t m = add(mesh, at + face * s * 0.35f, light, tone, open, 0.45f);
            uint32_t e[6];
            for (int k = 0; k < 6; ++k) {
                float t = k * kPi / 3.0f, reach = k % 2 ? between(0.35f, 0.6f) : between(0.85f, 1.25f);
                e[k] = add(mesh, at + (p * std::cos(t) + q * std::sin(t)) * reach, light, tone, open * (k % 2 ? 0.8f : 1.08f), 0.45f);
            }
            for (int k = 0; k < 6; ++k) mesh.indices.insert(mesh.indices.end(), {m, e[k], e[(k + 1) % 6]});
        }
    }

    void trunk(Mesh::Geometry& mesh, glm::vec3 foot, float height, float radius) {
        uint32_t first = uint32_t(mesh.vertices.size());
        for (int ring = 0; ring < 2; ++ring)
            for (int i = 0; i < 5; ++i) {
                float u = 2.0f * kPi * i / 5;
                glm::vec3 n(std::cos(u), 0.0f, std::sin(u));
                add(mesh, foot + n * radius * (ring ? 0.7f : 1.0f) + glm::vec3(0, ring ? height : -0.2f, 0), n,
                    {0.055f, 0.045f, 0.032f}, 0.45f, 0.0f);
            }
        for (uint32_t i = 0; i < 5; ++i) {
            uint32_t a = first + i, c = first + (i + 1) % 5;
            mesh.indices.insert(mesh.indices.end(), {a, a + 5, c, c, a + 5, c + 5});
        }
    }

    // edge: stands where its side can be seen, not deep in a wood.
    void tree(glm::vec3 foot, bool edge, bool alone) {
        static const glm::vec3 greens[] = {
            {0.056f, 0.104f, 0.020f}, {0.046f, 0.088f, 0.020f}, {0.070f, 0.120f, 0.022f}, {0.038f, 0.074f, 0.024f}};
        Mesh::Geometry& mesh = partAt(foot);
        const float height = between(2.9f, 5.2f) * (alone ? 0.95f : 1.05f), wide = height * between(0.28f, 0.44f);
        const glm::vec3 color = greens[size_t(between(0.0f, 3.999f))] * between(0.9f, 1.1f);
        const int detail = detailAt(foot, halfMap);
        static const int edgeSprays[] = {190, 70, 28, 12}, innerSprays[] = {44, 18, 10, 5};
        const int sprays = (edge ? edgeSprays : innerSprays)[detail];
        const float size = wide * (edge ? 1.75f : 1.45f) / std::sqrt(float(sprays) * (edge ? 0.9f : 1.6f)) * 1.25f;
        // A wood's margin is leafy to the ground; a tree on its own shows its trunk.
        const float clear = alone ? height * 0.20f : height * 0.06f;
        const glm::vec3 radii(wide, (height - clear) * 0.5f, wide);
        if (alone) trunk(mesh, foot, height * 0.45f, 0.10f);
        const glm::vec3 center = foot + glm::vec3(0.0f, clear + radii.y, 0.0f);
        casters.push_back({center, radii, {1.0f, 0.0f, 0.0f}, foot.y});
        mass(mesh, center, radii, color, sprays, size, edge ? -0.75f : 0.15f,
             edge ? 1.0f : 0.92f, detail == 0);
    }
};
}  // namespace

float Countryside::layoutOffset(uint32_t seed) { return hash(int(seed), 17, 9) * 900.0f; }

glm::vec2 Countryside::layout(glm::vec2 xz, float offset) {
    glm::vec2 p = xz + glm::vec2(offset, offset * 0.37f);
    p = {0.891f * p.x + 0.454f * p.y, -0.454f * p.x + 0.891f * p.y};
    return p + bend(p);
}

glm::vec2 Countryside::world(glm::vec2 layout, float offset) {
    glm::vec2 p = layout;
    for (int i = 0; i < 12; ++i) p = layout - bend(p);
    return glm::vec2(0.891f * p.x - 0.454f * p.y, 0.454f * p.x + 0.891f * p.y) / (0.891f * 0.891f + 0.454f * 0.454f) -
           glm::vec2(offset, offset * 0.37f);
}

std::vector<Countryside::Boundary> Countryside::boundaries(float offset, float half) {
    std::vector<Boundary> result;
    const glm::vec2 middle = layout({0, 0}, offset);
    const float reach = half * 1.5f + 16.0f;  // to the corners, and for the bends
    for (int row = int(std::floor((middle.y - reach) / kFieldSize.y)); row * kFieldSize.y < middle.y + reach; ++row) {
        const float shift = shiftOf(row);
        for (int column = int(std::floor((middle.x - reach + shift) / kFieldSize.x)) - 1;
             column * kFieldSize.x - shift < middle.x + reach; ++column)
            for (bool upright : {false, true})
                if (auto side = boundary(column, row, upright)) result.push_back(*side);
    }
    return result;
}

glm::ivec2 Countryside::fieldAt(glm::vec2 p) {
    int row = int(std::floor(p.y / kFieldSize.y));
    return {int(std::floor((p.x + shiftOf(row)) / kFieldSize.x)), row};
}

Countryside::Land Countryside::build(const TerrainSurround::Result& surround, float halfMap, uint32_t seed, glm::vec3 sunlight) {
    const Ground ground(surround.ground);
    const float offset = layoutOffset(seed);
    Land land;
    Planter planter{halfMap, {}, {}, std::mt19937(seed ^ 0xF1E1Du)};

    // Lakes that run on past the edge of the map, and a margin round them.
    std::unordered_map<int64_t, bool> wet;
    auto wetKey = [](int x, int z) { return (int64_t(x) << 32) ^ uint32_t(z); };
    for (const auto& v : surround.water.vertices)
        for (int z = -1; z <= 1; ++z)
            for (int x = -1; x <= 1; ++x)
                wet[wetKey(int(std::floor(v.position.x / 4.0f)) + x, int(std::floor(v.position.z / 4.0f)) + z)] = true;
    std::vector<Track> tracks;
    std::vector<glm::vec3> built;  // x, z and the radius to keep clear
    auto footing = [&](glm::vec2 p, float steepest, float clear = kClearStrip) -> std::optional<glm::vec3> {
        if (std::max(std::abs(p.x), std::abs(p.y)) < halfMap + clear || glm::length(p) > kFurthest) return {};
        if (wet.count(wetKey(int(std::floor(p.x / 4.0f)), int(std::floor(p.y / 4.0f))))) return {};
        for (glm::vec3 b : built)
            if (glm::distance(p, glm::vec2(b)) < b.z + 1.0f) return {};
        for (const Track& track : tracks)
            if (track.distance(p) < track.halfWidth + 1.1f) return {};
        auto hit = ground.at(p);
        if (!hit || hit->normal.y < steepest) return {};
        return glm::vec3(p.x, hit->height, p.y);
    };
    auto isWood = [&](glm::ivec2 field) { return hash(field.x, field.y, 5) < 0.15f; };

    // Farms near the map and one village further out, each on fairly level
    // ground that can be seen from the edge of the map.
    std::mt19937 siting(seed ^ 0xFA12u);
    auto roll = [&](float low, float high) { return std::uniform_real_distribution<float>(low, high)(siting); };
    auto direction = [](float angle) { return glm::vec2(std::cos(angle), std::sin(angle)); };
    auto put = [&](Buildings::Kind kind, glm::vec2 p, glm::vec2 along) {
        auto foot = footing(p, 0.93f);
        const float radius = Buildings::reach(kind);
        if (!foot) return false;
        for (glm::vec3 b : built)
            if (glm::distance(p, glm::vec2(b)) < b.z + radius) return false;
        std::vector<Buildings::Block> blocks;
        Buildings::add(planter.partAt(*foot), blocks, kind, *foot, glm::normalize(along), siting);
        for (const auto& block : blocks) planter.casters.push_back({block.center, block.radii, block.along, foot->y, true});
        built.push_back({p.x, p.y, radius});
        return true;
    };
    // How well a place would do, or nothing if it will not.
    auto suits = [&](glm::vec2 p, float radius) -> std::optional<float> {
        float low = 1e9f, high = -1e9f;
        for (int i = 0; i < 17; ++i) {
            glm::vec2 q = p + direction(i * kPi / 4.0f) * radius * (i == 16 ? 0.0f : i < 8 ? 0.5f : 1.0f);
            auto foot = footing(q, 0.90f);
            if (!foot || isWood(fieldAt(layout(q, offset)))) return {};
            low = std::min(low, foot->y);
            high = std::max(high, foot->y);
        }
        if (high - low > radius * 0.28f) return {};
        auto end = ground.at(p);
        if (!end) return {};
        // From places along the nearest side of the map: how much is in the way.
        const float rim = halfMap + 0.5f;
        const bool east = std::abs(p.x) > std::abs(p.y);
        const glm::vec2 nearest = p * rim / std::max(std::abs(p.x), std::abs(p.y));
        float hidden = 0.0f;
        for (int k = -2; k <= 2; ++k) {
            glm::vec2 from = nearest;
            float& slide = east ? from.y : from.x;
            slide = std::clamp(slide + k * 25.0f, -rim, rim);
            auto start = ground.at(from);
            float over = start ? 0.0f : 4.0f;
            for (int i = 1; start && i < 16; ++i) {
                const float t = i / 16.0f;
                const glm::vec2 q = glm::mix(from, p, t);
                if (auto hit = ground.at(q))
                    over = std::max(over, hit->height + (isWood(fieldAt(layout(q, offset))) ? 3.5f : 0.0f) -
                                              glm::mix(start->height + 1.6f, end->height + 1.0f, t));
            }
            hidden += std::min(over, 4.0f) / 5.0f;
        }
        return high - low + hidden * 3.0f - 0.05f * end->height;
    };
    auto findSite = [&](float nearest, float furthest, float radius, float apart) {
        std::optional<glm::vec2> best;
        float bestScore = 1e9f;
        for (int i = 0; i < 700; ++i) {
            glm::vec2 way = direction(roll(0.0f, 2.0f * kPi));
            glm::vec2 p = way * (halfMap / std::max(std::abs(way.x), std::abs(way.y)) + roll(nearest, furthest));
            bool crowded = false;
            for (glm::vec3 b : built) crowded |= glm::dot(glm::normalize(glm::vec2(b)), glm::normalize(p)) > std::cos(apart);
            if (crowded) continue;
            auto score = suits(p, radius);
            if (score && *score < bestScore) bestScore = *score, best = p;
        }
        return best;
    };
    using Buildings::Kind;
    // A few trees standing round the buildings.
    auto shelter = [&](glm::vec2 site, float nearest, float furthest, int count) {
        for (int i = 0; i < count; ++i)
            if (auto foot = footing(site + direction(roll(0.0f, 2.0f * kPi)) * roll(nearest, furthest), 0.86f)) planter.tree(*foot, true, true);
    };
    if (auto site = findSite(55.0f, 125.0f, 17.0f, 0.9f)) {
        // One street, seen side on, with the church at its head.
        const glm::vec2 out = glm::normalize(*site), street = glm::normalize(glm::vec2(-out.y, out.x) + out * roll(-0.35f, 0.35f));
        const glm::vec2 side(-street.y, street.x);
        put(Kind::Church, *site + side * 8.6f, street);
        for (int i = -4; i <= 4; ++i)
            for (float hand : {-1.0f, 1.0f})
                if (roll(0.0f, 1.0f) < 0.86f)
                    put(roll(0.0f, 1.0f) < 0.1f ? Kind::Barn : Kind::House,
                        *site + street * (i * 6.1f + roll(-0.7f, 0.7f)) + side * hand * roll(3.1f, 4.0f), street + side * roll(-0.12f, 0.12f));
        tracks.push_back({*site - street * 44.0f, *site + street * 44.0f, 0.75f});
        shelter(*site, 6.0f, 32.0f, 16);
        if (auto hit = ground.at(*site)) land.village = glm::vec3(site->x, hit->height, site->y);
    }
    for (int farm = 0; farm < 3; ++farm) {
        auto site = findSite(24.0f, 62.0f, 11.0f, 1.1f);
        if (!site) break;
        // Buildings round three sides of a yard.
        const glm::vec2 out = glm::normalize(*site), a = glm::normalize(glm::vec2(-out.y, out.x) + out * roll(-0.5f, 0.5f)), c(-a.y, a.x);
        put(Kind::House, *site - a * 6.4f + c * roll(-1.0f, 1.0f), c);
        put(Kind::Barn, *site + c * 5.4f, a);
        put(Kind::Barn, *site + a * 8.0f, c);
        put(Kind::Shed, *site - c * 5.8f + a * roll(-0.4f, 0.4f), a);
        tracks.push_back({*site - a * 2.0f, *site + a * 2.0f, 2.7f});
        tracks.push_back({*site - a * 1.5f, *site - a * 3.4f - c * 30.0f, 0.65f});
        shelter(*site, 9.0f, 17.0f, 7);
        if (auto hit = ground.at(*site)) land.farms.push_back({site->x, hit->height, site->y});
    }

    // Hedges, a short length at a time along each side of the fields.
    auto hedge = [&](const Boundary& side) {
        const glm::vec2 from = side.from, to = side.to;
        const float length = glm::distance(from, to), height = side.height, gate = side.gate;
        const glm::vec3 color = side.color;
        for (float along = 0.0f; along < length;) {
            glm::vec2 p = world(glm::mix(from, to, along / length), offset);
            const int detail = detailAt({p.x, 0.0f, p.y}, halfMap);
            static const float pieces[] = {1.2f, 1.5f, 2.2f, 3.6f}, sizes[] = {0.17f, 0.27f, 0.45f, 0.62f};
            static const int sprays[] = {40, 20, 9, 6};
            const float piece = pieces[detail];
            const float place = along;
            along += piece;
            if (std::abs(place / length - gate) < kGateway / length) continue;  // the gateway
            glm::vec2 q = world(glm::mix(from, to, std::min(along / length, 1.0f)), offset), step = q - p;
            if (glm::length(step) < 0.1f) continue;
            auto foot = footing(p, 0.80f);
            if (!foot) {
                if (std::max(std::abs(p.x), std::abs(p.y)) < halfMap + kClearStrip)
                    if (auto join = footing(p, 0.80f, 0.0f)) {
                        const glm::vec2 way = glm::normalize(step);
                        const auto ahead = ground.at(p + way);
                        land.joins.push_back({*join, {way.x, ahead ? ahead->height - join->y : 0.0f, way.y}, height, side.line});
                    }
                continue;
            }
            // Round clumps, longer than they are apart, make one ragged hedge.
            float tall = height * planter.between(0.78f, 1.15f) * (planter.between(0.0f, 1.0f) < 0.12f ? 1.5f : 1.0f);
            const glm::vec3 radii(piece * 0.95f, tall * 0.62f, 0.62f);
            const glm::vec3 center = *foot + glm::vec3(0.0f, tall * 0.42f, 0.0f);
            const glm::vec3 direction = glm::normalize(glm::vec3(step.x, 0.0f, step.y));
            planter.casters.push_back({center, radii, direction, foot->y});
            planter.mass(planter.partAt(*foot), center, radii, color, sprays[detail], sizes[detail], -0.1f, 0.95f,
                         detail == 0, direction);
            land.hedge += piece;
            if (planter.between(0.0f, 1.0f) < piece / 26.0f) {
                planter.tree(*foot, true, true);
                ++land.trees;
            }
        }
    };
    const glm::vec2 middle = layout({0, 0}, offset);
    const int reach = int(kFurthest / kFieldSize.y) + 2, midRow = int(std::floor(middle.y / kFieldSize.y));
    for (int row = midRow - reach; row <= midRow + reach; ++row) {
        const float bottom = row * kFieldSize.y, shift = shiftOf(row);
        const int midColumn = int(std::floor((middle.x + shift) / kFieldSize.x)), across = int(kFurthest / kFieldSize.x) + 2;
        for (int column = midColumn - across; column <= midColumn + across; ++column) {
            const float left = column * kFieldSize.x - shift;
            const int id = column * 911 + row * 37;
            for (bool upright : {false, true})
                if (auto side = boundary(column, row, upright)) hedge(*side);
            const glm::ivec2 field(column, row);
            if (!isWood(field)) continue;
            // Woods fill the field, or stand as a rounded copse within it.
            constexpr float kApart = 2.5f;
            const bool copse = hash(column, row, 6) < 0.45f;
            const int nx = int(kFieldSize.x / kApart), nz = int(kFieldSize.y / kApart);
            auto inside = [&](int x, int z) {
                if (x < 0 || z < 0 || x >= nx || z >= nz) return false;
                if (!copse) return true;
                glm::vec2 c((x + 0.5f) / nx * 2 - 1, (z + 0.5f) / nz * 2 - 1);
                return glm::length(c) < 0.62f + 0.22f * std::sin(std::atan2(c.y, c.x) * 3.0f + float(id));
            };
            auto place = [&](int x, int z) {
                glm::vec2 jitter(hash(x + id * 31, z, 11) - 0.5f, hash(x + id * 31, z, 12) - 0.5f);
                return world(glm::vec2(left, bottom) + (glm::vec2(x, z) + 0.5f + jitter * 0.8f) * kApart, offset);
            };
            for (int z = 0; z < nz; ++z)
                for (int x = 0; x < nx; ++x) {
                    if (!inside(x, z)) continue;
                    auto foot = footing(place(x, z), 0.72f);
                    if (!foot) continue;
                    bool edge = false;
                    for (auto [dx, dz] : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}})
                        edge |= !inside(x + dx, z + dz) || !footing(place(x + dx, z + dz), 0.72f);
                    planter.tree(*foot, edge, false);
                    ++land.trees;
                }
        }
    }

    for (const Mesh::Geometry& part : planter.parts) {
        if (part.indices.empty()) continue;
        Chunk chunk;
        chunk.firstIndex = uint32_t(land.mesh.indices.size());
        chunk.indexCount = uint32_t(part.indices.size());
        glm::vec3 low(1e9f), high(-1e9f);
        for (const Vertex& v : part.vertices) {
            low = glm::min(low, v.position);
            high = glm::max(high, v.position);
        }
        chunk.center = (low + high) * 0.5f;
        chunk.radius = glm::distance(low, high) * 0.5f;
        const uint32_t base = uint32_t(land.mesh.vertices.size());
        land.mesh.vertices.insert(land.mesh.vertices.end(), part.vertices.begin(), part.vertices.end());
        for (uint32_t i : part.indices) land.mesh.indices.push_back(base + i);
        land.chunks.push_back(chunk);
    }
    land.shade = bakeShade(ground, planter.casters, tracks, sunlight);
    return land;
}
