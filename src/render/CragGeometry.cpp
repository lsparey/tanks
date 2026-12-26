#include "CragGeometry.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <random>
#include <unordered_map>
#include <utility>

namespace {
constexpr float kPi = 3.14159265f;

float hash(int x, int y, int z) {
    uint32_t h = uint32_t(x) * 374761393u + uint32_t(y) * 668265263u + uint32_t(z) * 2147483647u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= h >> 16;
    return float(h & 0xFFFFFFu) / float(0xFFFFFFu);
}

float noise(glm::vec3 p) {
    glm::vec3 cell = glm::floor(p), f = p - cell;
    f = f * f * (3.0f - 2.0f * f);
    int x = int(cell.x), y = int(cell.y), z = int(cell.z);
    auto row = [&](int j, int k) { return glm::mix(hash(x, y + j, z + k), hash(x + 1, y + j, z + k), f.x); };
    return glm::mix(glm::mix(row(0, 0), row(1, 0), f.y), glm::mix(row(0, 1), row(1, 1), f.y), f.z);
}

float fractal(glm::vec3 p) {
    return (noise(p) * 0.5f + noise(p * 2.03f) * 0.25f + noise(p * 4.1f) * 0.125f) / 0.875f;
}

// Layers of rock, thick and thin, tilted a few degrees the same way across the
// whole map. Level is height measured square to them.
struct Beds {
    glm::vec2 dip;
    std::vector<float> tops;  // rising; bed i lies between tops[i] and tops[i + 1]
    float lowest;

    Beds(uint32_t seed, float low, float high) : lowest(low) {
        float turn = hash(int(seed), 3, 1) * 2.0f * kPi;
        dip = glm::vec2(std::cos(turn), std::sin(turn)) * 0.07f;
        for (float y = low; y < high;) {
            tops.push_back(y);
            float pick = hash(int(seed), int(tops.size()), 5);
            y += glm::mix(0.34f, 0.95f, pick * pick);
        }
        tops.push_back(high);
    }
    float level(glm::vec2 p, float y) const { return y + glm::dot(dip, p); }
    int at(float level) const {
        int i = int(std::upper_bound(tops.begin(), tops.end(), level) - tops.begin()) - 1;
        return std::clamp(i, 0, int(tops.size()) - 2);
    }
};

struct Block {
    glm::vec3 centre, along, up, out;  // out points away from the hillside
    glm::vec3 half;                    // along, up, out
    glm::vec3 tint;
    float shade;  // how dark the crevice under it is
    float mossy;
};

// A slab of stone with worn edges and a few corners broken off. Its back and
// underside are in the ground and are left out.
void addBlock(Mesh::Geometry& mesh, const Block& block, std::mt19937& rng) {
    auto between = [&](float low, float high) { return std::uniform_real_distribution<float>(low, high)(rng); };
    const glm::vec3 half = block.half;
    const float bevel = std::min({0.055f, half.x * 0.3f, half.y * 0.35f});
    // Corners and edges sheared off along flat breaks.
    struct Cut {
        glm::vec3 normal;
        float distance;
    };
    std::vector<Cut> cuts;
    for (int i = 0; i < 6; ++i) {
        // The first two take a whole end off at an angle.
        const float end = i & 1 ? 1.0f : -1.0f;
        glm::vec3 n = glm::normalize(i < 2 ? glm::vec3(end, between(-0.25f, 0.45f), between(0.25f, 1.1f))
                                           : glm::vec3(end * between(0.1f, 1.0f), between(-0.5f, 1.1f), between(0.4f, 1.0f)));
        float corner = glm::dot(glm::abs(n), half);
        cuts.push_back({n, corner - between(0.04f, i < 2 ? 0.42f : 0.30f) * std::min(corner, 0.9f)});
    }
    const float lean = between(-0.12f, 0.34f);   // the face leans back or overhangs
    const float skew = between(-0.26f, 0.26f);   // and is not square to the bed
    const glm::vec3 origin = block.centre;

    auto place = [&](glm::vec3 p) {
        glm::vec3 inner = glm::clamp(p, -(half - bevel), half - bevel);
        glm::vec3 away = p - inner;
        if (glm::dot(away, away) > 1e-10f) p = inner + glm::normalize(away) * bevel;
        for (const Cut& cut : cuts) p -= cut.normal * std::max(glm::dot(p, cut.normal) - cut.distance, 0.0f);
        p.z -= (lean * p.y + skew * p.x) * glm::smoothstep(-half.z, half.z, p.z);
        glm::vec3 world = origin + block.along * p.x + block.up * p.y + block.out * p.z;
        // Uneven faces, with thin partings where softer layers have worn back.
        float parting = noise(glm::vec3(world.x * 0.6f, world.y * 7.0f, world.z * 0.6f));
        float front = glm::smoothstep(0.0f, half.z, p.z);
        world += block.out * front * ((fractal(world * 1.5f) - 0.5f) * 0.42f - glm::smoothstep(0.48f, 0.62f, parting) * 0.085f);
        world += block.up * (fractal(world * 1.9f + 31.0f) - 0.5f) * 0.17f;
        return world;
    };
    auto lines = [&](float extent, int pieces) {
        std::vector<float> at{-extent};
        for (int i = 0; i <= pieces; ++i) at.push_back(glm::mix(-extent + bevel, extent - bevel, float(i) / pieces));
        at.push_back(extent);
        return at;
    };
    const std::vector<float> xs = lines(half.x, std::clamp(int(half.x * 2.0f / 0.32f), 2, 7)),
                             ys = lines(half.y, std::clamp(int(half.y * 2.0f / 0.15f), 2, 5)),
                             zs = lines(half.z, 3);
    std::map<std::array<int, 3>, uint32_t> welded;
    const uint32_t first = uint32_t(mesh.vertices.size());
    std::vector<glm::vec3> local;
    auto vertex = [&](int x, int y, int z) {
        auto [it, added] = welded.try_emplace({x, y, z}, uint32_t(mesh.vertices.size()));
        if (added) {
            glm::vec3 p(xs[x], ys[y], zs[z]);
            local.push_back(p);
            mesh.vertices.push_back({place(p), glm::vec3(0.0f), block.tint, {1.0f, 0.0f}});
        }
        return it->second;
    };
    auto quad = [&](uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
        mesh.indices.insert(mesh.indices.end(), {a, b, c, a, c, d});
    };
    const int nx = int(xs.size()) - 1, ny = int(ys.size()) - 1, nz = int(zs.size()) - 1;
    const size_t firstIndex = mesh.indices.size();
    for (int x = 0; x < nx; ++x) {
        for (int y = 0; y < ny; ++y)
            quad(vertex(x, y, nz), vertex(x + 1, y, nz), vertex(x + 1, y + 1, nz), vertex(x, y + 1, nz));
        for (int z = 0; z < nz; ++z)
            quad(vertex(x, ny, z), vertex(x, ny, z + 1), vertex(x + 1, ny, z + 1), vertex(x + 1, ny, z));
    }
    for (int y = 0; y < ny; ++y)
        for (int z = 0; z < nz; ++z) {
            quad(vertex(0, y, z), vertex(0, y, z + 1), vertex(0, y + 1, z + 1), vertex(0, y + 1, z));
            quad(vertex(nx, y, z), vertex(nx, y + 1, z), vertex(nx, y + 1, z + 1), vertex(nx, y, z + 1));
        }
    // Area-weighted, so the broad faces stay flat and only the edges turn.
    for (size_t i = firstIndex; i < mesh.indices.size(); i += 3) {
        Vertex &a = mesh.vertices[mesh.indices[i]], &b = mesh.vertices[mesh.indices[i + 1]],
               &c = mesh.vertices[mesh.indices[i + 2]];
        glm::vec3 n = glm::cross(b.position - a.position, c.position - a.position);
        a.normal += n;
        b.normal += n;
        c.normal += n;
    }
    for (size_t i = first; i < mesh.vertices.size(); ++i) {
        Vertex& v = mesh.vertices[i];
        const glm::vec3 p = local[i - first];
        float length = glm::length(v.normal);
        v.normal = length > 1e-9f ? v.normal / length : block.up;
        // Dark under the bed above and in the joint below; paler worn edges.
        float base = glm::smoothstep(-half.y * 0.2f, -half.y, p.y) * block.shade;
        float back = glm::smoothstep(half.z * 0.4f, -half.z * 0.6f, p.z) * glm::smoothstep(0.5f, 0.9f, v.normal.y);
        float side = glm::smoothstep(0.5f, 0.9f, std::abs(glm::dot(v.normal, block.along)));
        float open = 0.95f - 0.55f * base - 0.35f * back - 0.35f * side;
        float patch = fractal(v.position * 1.6f + 57.0f);
        v.uv = {glm::clamp(open, 0.3f, 1.0f),
                glm::clamp(glm::smoothstep(0.35f, 1.2f, v.normal.y + (patch - 0.5f) * 1.8f + base * 0.4f) * block.mossy,
                           0.0f, 1.0f)};
        v.color *= (0.86f + 0.28f * fractal(v.position * 0.8f + 11.0f)) * glm::mix(0.80f, 1.0f, open);
    }
}
}  // namespace

CragGeometry::Crags CragGeometry::build(const Ground& ground, uint32_t seed) {
    constexpr float kStep = 0.55f, kEdgeMargin = 1.5f;
    Crags crags;
    const float half = ground.halfSize - kEdgeMargin;

    // Steep, bare spots, each somewhere on a face.
    struct Spot {
        glm::vec2 at;
        float height;
    };
    auto isFace = [&](glm::vec2 p) {
        return std::abs(p.x) < half && std::abs(p.y) < half && ground.normal(p.x, p.y).y < kFaceNormalY &&
               ground.bare(p.x, p.y) > 0.45f;
    };
    std::vector<Spot> spots;
    float low = 1e9f, high = -1e9f;
    const int cells = int(2.0f * half / kStep);
    for (int z = 0; z < cells; ++z)
        for (int x = 0; x < cells; ++x) {
            glm::vec2 jitter(hash(x, z, int(seed)), hash(x, z, int(seed) + 7));
            glm::vec2 p = (glm::vec2(x, z) + jitter) * kStep - half;
            if (!isFace(p)) continue;
            float y = ground.height(p.x, p.y);
            spots.push_back({p, y});
            low = std::min(low, y);
            high = std::max(high, y);
        }
    if (spots.empty()) return crags;

    std::mt19937 rng(seed ^ 0xC4A6u);
    auto between = [&](float a, float b) { return std::uniform_real_distribution<float>(a, b)(rng); };
    std::shuffle(spots.begin(), spots.end(), rng);
    const float tilt = 0.08f * ground.halfSize * 2.0f;
    const Beds beds(seed, low - tilt - 1.0f, high + tilt + 1.0f);
    const glm::vec3 up = glm::normalize(glm::vec3(beds.dip.x, 1.0f, beds.dip.y));

    struct Placed {
        glm::vec2 at;
        float halfLength;
    };
    std::unordered_map<int, std::vector<Placed>> taken;
    std::map<std::pair<int, int>, std::vector<Block>> chunks;
    std::vector<std::pair<glm::vec2, glm::vec2>> feet;  // position, downhill
    // Long pieces first, then shorter ones to fill what is left between them.
    for (float size : {1.0f, 0.6f, 0.36f})
    for (const Spot& spot : spots) {
        const int bed = beds.at(beds.level(spot.at, spot.height));
        const float bottom = beds.tops[bed], top = beds.tops[bed + 1];
        const float thickness = top - bottom, middle = (top + bottom) * 0.5f;
        // Slide along the slope to where the middle of this bed comes out.
        glm::vec2 p = spot.at, fall(0.0f);
        float slope = 0.0f;
        for (int i = 0; i < 4; ++i) {
            glm::vec3 n = ground.normal(p.x, p.y);
            fall = glm::vec2(n.x, n.z) / std::max(n.y, 0.2f);
            slope = glm::length(fall);
            if (slope < 0.3f) break;
            fall /= slope;
            float above = beds.level(p, ground.height(p.x, p.y)) - middle;
            p += fall * glm::clamp(above / slope, -0.6f, 0.6f);
        }
        if (slope < 0.3f || !isFace(p) || std::abs(beds.level(p, ground.height(p.x, p.y)) - middle) > 0.2f) continue;

        // As long as the face stays straight.
        const glm::vec2 along(-fall.y, fall.x);
        float halfLength = size * between(0.6f, 1.35f) * glm::mix(0.8f, 1.25f, std::min(thickness, 1.0f));
        auto strays = [&](float distance) {
            glm::vec2 q = p + along * distance;
            return std::abs(beds.level(q, ground.height(q.x, q.y)) - middle) > thickness * 0.35f + 0.08f;
        };
        while (halfLength > 0.2f && (strays(halfLength) || strays(-halfLength))) halfLength *= 0.75f;
        if (halfLength <= 0.2f) continue;
        auto& row = taken[bed];
        if (std::any_of(row.begin(), row.end(), [&](const Placed& other) {
                return glm::distance(other.at, p) < (other.halfLength + halfLength) * 0.84f;
            }))
            continue;
        const float run = std::min(thickness * 0.5f / slope, 0.8f);
        const float reach = run + between(-0.06f, 0.30f);  // in front of the slope
        const float depth = run + 0.35f;                   // and into it
        if (!ground.allowed(p, std::hypot(halfLength, reach))) continue;
        row.push_back({p, halfLength});
        // Some have fallen out, leaving a gap in the bed.
        if (hash(int(p.x * 7.0f), int(p.y * 7.0f), bed) < 0.10f) continue;

        Block block;
        float turn = between(-0.20f, 0.20f);
        glm::vec2 facing = fall * std::cos(turn) + along * std::sin(turn);
        glm::vec3 out = glm::normalize(glm::vec3(facing.x, 0.0f, facing.y) - up * glm::dot(glm::vec3(facing.x, 0.0f, facing.y), up));
        block.up = up;
        block.out = out;
        block.along = glm::cross(up, out);
        constexpr float kBuried = 0.12f;  // reaches below its bed, so no gap shows
        block.half = {halfLength, (thickness + kBuried) * 0.5f, (reach + depth) * 0.5f};
        float y = middle - glm::dot(beds.dip, p) - kBuried * 0.5f;
        block.centre = glm::vec3(p.x, y, p.y) + out * ((reach - depth) * 0.5f);
        // Each bed has its own shade of grey; a few are warmer.
        float grey = glm::mix(0.88f, 1.16f, hash(bed, 11, int(seed)));
        block.tint = glm::mix(glm::vec3(1.0f), glm::vec3(1.06f, 0.99f, 0.88f), hash(bed, 23, int(seed))) * grey;
        block.shade = 1.0f;
        block.mossy = 0.35f + 0.45f * hash(bed, 31, int(seed));
        chunks[{int(std::floor(p.x / kChunkSize)), int(std::floor(p.y / kChunkSize))}].push_back(block);
        feet.push_back({p, fall});
        ++crags.ledges;
    }

    for (const auto& [cell, blocks] : chunks) {
        const size_t firstVertex = crags.mesh.vertices.size();
        Chunk chunk;
        chunk.firstIndex = uint32_t(crags.mesh.indices.size());
        for (const Block& block : blocks) addBlock(crags.mesh, block, rng);
        chunk.indexCount = uint32_t(crags.mesh.indices.size()) - chunk.firstIndex;
        glm::vec3 lowest(1e9f), highest(-1e9f);
        for (size_t i = firstVertex; i < crags.mesh.vertices.size(); ++i) {
            lowest = glm::min(lowest, crags.mesh.vertices[i].position);
            highest = glm::max(highest, crags.mesh.vertices[i].position);
        }
        chunk.center = (lowest + highest) * 0.5f;
        chunk.radius = glm::distance(lowest, highest) * 0.5f;
        crags.chunks.push_back(chunk);
    }

    // The face with most stone within a few metres, away from the map's edge.
    int most = 0;
    for (size_t i = 0; i < feet.size(); i += 3) {
        if (std::max(std::abs(feet[i].first.x), std::abs(feet[i].first.y)) > half * 0.85f) continue;
        int near = 0;
        glm::vec2 centre(0.0f), away(0.0f);
        for (const auto& [at, fall] : feet)
            if (glm::distance(at, feet[i].first) < 5.0f) {
                ++near;
                centre += at;
                away += fall;
            }
        if (near <= most || glm::length(away) < 1e-3f) continue;
        most = near;
        centre /= float(near);
        crags.best = {centre.x, ground.height(centre.x, centre.y), centre.y};
        crags.downhill = glm::normalize(away);
    }

    // What has come down rests where the slope below the face eases off.
    for (const auto& [at, fall] : feet) {
        if (between(0.0f, 1.0f) > 0.22f) continue;
        glm::vec2 p = at;
        glm::vec3 n(0.0f);
        bool rests = false;
        for (float d = 0.5f; d < 9.0f && !rests; d += 0.5f) {
            p = at + fall * d;
            if (std::max(std::abs(p.x), std::abs(p.y)) > half) break;
            n = ground.normal(p.x, p.y);
            rests = n.y > 0.87f;
        }
        if (!rests) continue;
        // Bigger ones roll further from the foot.
        float pick = between(0.0f, 1.0f), scale = glm::mix(0.12f, 0.85f, pick * pick * pick);
        p += fall * (scale * between(0.4f, 2.2f)) + glm::vec2(-fall.y, fall.x) * between(-0.8f, 0.8f);
        if (std::max(std::abs(p.x), std::abs(p.y)) > half) continue;
        // The caller still checks routes, water and spawns.
        crags.fallen.push_back({p, between(0.0f, 2.0f * kPi), scale});
    }
    std::sort(crags.fallen.begin(), crags.fallen.end(),
              [](const FallenBlock& a, const FallenBlock& b) { return a.scale > b.scale; });
    return crags;
}
