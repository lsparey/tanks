#include "TerrainSurround.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace TerrainSurround {
namespace {
constexpr float kFirstRing = 0.5f;      // narrow, so shores start cleanly
constexpr float kRingGrowth = 1.13f;
constexpr float kMaxRingStep = 26.0f;
constexpr float kRounding = 1.2f;       // outer rings are circles, not squares

float unit(int x, int z, uint32_t seed) {
    uint32_t h = uint32_t(x) * 374761393u + uint32_t(z) * 668265263u + seed * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return float((h ^ (h >> 16)) & 0xffffffu) / float(0xffffffu);
}
float noise(glm::vec2 p, uint32_t seed) {
    glm::vec2 cell = glm::floor(p), t = p - cell;
    t = t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
    int x = int(cell.x), z = int(cell.y);
    return glm::mix(glm::mix(unit(x, z, seed), unit(x + 1, z, seed), t.x),
                    glm::mix(unit(x, z + 1, seed), unit(x + 1, z + 1, seed), t.x), t.y);
}
// Point on the square's perimeter, s in [0, 4) with corners at whole numbers.
glm::vec2 perimeter(float s, float half) {
    int side = int(s) % 4;
    float t = (s - std::floor(s)) * 2 - 1;
    constexpr glm::vec2 start[]{{0, -1}, {1, 0}, {0, 1}, {-1, 0}}, along[]{{1, 0}, {0, 1}, {-1, 0}, {0, -1}};
    return (start[side] + along[side] * t) * half;
}
// Outward run of a lake cut off by the terrain edge, for one column.
struct Shore {
    float level = 0, reach = 0; // reach: distance from the edge to the new waterline
    float influence = 0;        // 1 beside water, falling to 0 a few columns along the dry edge
    bool river = false;         // and so are the columns beside one
};
// A river leaving the map. It keeps to the columns it starts on, so its banks
// lie along them, and it winds because they do.
struct Valley {
    float level = 0, influence = 0; // influence: 1 on the river, 0 far to either side
    float columns = 0;              // how many columns from the water
};
constexpr float kRiverRun = 150.0f;   // where it is lost to sight
constexpr int kValleyColumns = 44;

std::vector<Shore> findShores(const std::vector<std::optional<float>>& water, float spacing, uint32_t seed,
                              const std::vector<char>& isRiver) {
    const int n = int(water.size());
    std::vector<Shore> shores(n);
    auto joined = [&](int a, int b) { return water[a] && water[b] && std::abs(*water[a] - *water[b]) < .05f; };
    for (int start = 0; start < n; ++start) {
        if (!water[start] || joined((start + n - 1) % n, start)) continue;
        int length = 1;
        while (length < n && joined((start + length - 1) % n, (start + length) % n)) ++length;
        bool river = false;
        for (int k = 0; k < length; ++k) river |= isRiver[(start + k) % n] != 0;
        // A rounded bay, no deeper than it is wide, with an uneven outline.
        float depth = std::clamp(length * spacing * .38f, 1.5f, 20.0f);
        for (int k = 0; k < length; ++k) {
            float u = (k + .5f) / length * 2 - 1;
            float wobble = .72f + .5f * noise({k * spacing / 7.0f, float(start)}, seed ^ 0x5b0u);
            shores[(start + k) % n] = {*water[start], river ? kRiverRun : std::max(depth * std::sqrt(1 - u * u) * wobble, .3f), 1, river};
        }
        // Keep the dry ground at each end above the water.
        constexpr int kEnds = 6;
        for (int k = 1; k <= kEnds; ++k)
            for (int c : {(start - k + 2 * n) % n, (start + length - 1 + k) % n})
                if (!water[c] && shores[c].influence < 1 - float(k) / (kEnds + 1))
                    shores[c] = {*water[start], 0, 1 - float(k) / (kEnds + 1), river};
    }
    return shores;
}
std::vector<Valley> findValleys(const std::vector<Shore>& shores) {
    const int n = int(shores.size());
    std::vector<Valley> valleys(n);
    for (int c = 0; c < n; ++c) {
        if (shores[c].reach <= 0 || !shores[c].river) continue;
        for (int k = -kValleyColumns; k <= kValleyColumns; ++k) {
            Valley& v = valleys[(c + k + n) % n];
            const float influence = 1 - glm::smoothstep(0.0f, 1.0f, std::abs(float(k)) / (kValleyColumns + 1));
            if (influence > v.influence) v = {shores[c].level, influence, std::abs(float(k))};
        }
    }
    return valleys;
}
} // namespace

Result build(const TerrainSurface& ground, uint32_t seed, const MacroTerrain::Settings* macro,
             const std::function<std::optional<float>(float, float)>& waterLevel) {
    const auto& hm = ground.heightmap();
    const float half = hm.worldSize * .5f;
    Result result;
    auto& mesh = result.ground;
    auto add = [&](glm::vec3 p, glm::vec3 normal, float moisture) {
        mesh.vertices.push_back({p, normal, {moisture, 0}});
    };

    // Ring zero is every edge vertex of the terrain, position and normal, so
    // the two meshes meet without cracks or a lighting seam.
    const int q = hm.resolution - 1, edgeCount = q * 4;
    double heightSum = 0;
    for (int i = 0; i < edgeCount; ++i) {
        int side = i / q, k = i % q;
        int x = side == 0 ? k : side == 1 ? q : side == 2 ? q - k : 0;
        int z = side == 0 ? 0 : side == 1 ? k : side == 2 ? q : q - k;
        glm::vec3 p = ground.position(x, z);
        add(p, ground.shadingNormals()[size_t(z) * hm.resolution + x], waterLevel(p.x, p.z) ? 1.0f : 0.0f);
        heightSum += hm.at(x, z);
    }
    const float base = float(heightSum / edgeCount);

    // The macro recipe depends only on world position and seed, so the same
    // settings over a larger square reproduce the map's landform and carry on
    // past its edge. A coarse grid is enough beneath this mesh.
    std::optional<TerrainSurface> landform;
    if (macro) landform.emplace(MacroTerrain::generate(401, kOuterRadius * 2, seed, *macro).heightmap);
    // Playable relief is steep for its width; continued for hundreds of units
    // its valley sides would become mountains. Ease into a limited range.
    auto regional = [&](glm::vec2 p, float distance) {
        if (!landform) return base;
        float x = std::clamp(p.x, -kOuterRadius, kOuterRadius), z = std::clamp(p.y, -kOuterRadius, kOuterRadius);
        float relative = landform->heightAt(x, z) - base;
        float limit = relative > 0 ? 24.0f : 7.0f;
        return base + glm::mix(relative, limit * std::tanh(relative / limit), glm::smoothstep(0.0f, 60.0f, distance));
    };
    auto distantHills = [&](glm::vec2 p, float distance) {
        float hills = .7f * noise(p / 150.0f, seed ^ 0x51a7u) + .3f * noise(p / 62.0f, seed ^ 0x7c3du);
        return 38.0f * hills * hills * glm::smoothstep(25.0f, 330.0f, distance) +
               // A last rise hides where the mesh stops.
               14.0f * glm::smoothstep(400.0f, 560.0f, distance);
    };

    struct Column { glm::vec2 edge; float correction, broad; };
    std::vector<Column> columns(kColumns);
    std::vector<std::optional<float>> water(kColumns);
    std::vector<char> isRiver(kColumns, !macro); // the only water at the edge of a basic map
    const auto river = macro ? MacroTerrain::river(seed, *macro, hm.worldSize) : std::nullopt;
    for (int c = 0; c < kColumns; ++c) {
        glm::vec2 edge = perimeter(float(c) * 4 / kColumns, half);
        // Erosion, outcrops and lake beds moved the edge off the raw landform.
        columns[c] = {edge, ground.heightAt(edge.x, edge.y) - regional(edge, 0), 0};
        water[c] = waterLevel(edge.x, edge.y);
        if (river)
            if (const auto place = river->at(edge); place.distance < place.half) isRiver[c] = 1;
    }
    const auto shores = findShores(water, half * 8 / kColumns, seed, isRiver);
    const auto valleys = findValleys(shores);
    // Only the broad part of that difference is carried far out: gullies and
    // ledges would otherwise be drawn into straight furrows.
    constexpr int kReach = 20;
    for (int c = 0; c < kColumns; ++c) {
        float sum = 0, weights = 0;
        for (int k = -kReach; k <= kReach; ++k) {
            float weight = 1 - std::abs(float(k)) / (kReach + 1);
            sum += weight * columns[(c + k + kColumns) % kColumns].correction;
            weights += weight;
        }
        columns[c].broad = sum / weights;
    }

    const uint32_t firstRing = uint32_t(mesh.vertices.size());
    std::vector<float> distances{kFirstRing};
    for (float step = kFirstRing; distances.back() < kOuterRadius - half * kRounding;) {
        step = std::min(step * kRingGrowth, kMaxRingStep);
        distances.push_back(std::min(distances.back() + step, kOuterRadius - half * kRounding));
    }
    const int rings = int(distances.size());
    // Beside a lake, rings bend so that this one lies along the new waterline;
    // cutting it across the mesh instead leaves a saw-toothed shore.
    constexpr int kShoreRing = 8;
    auto ringDistance = [&](int ring, const Shore& shore) {
        float distance = distances[ring], line = distances[kShoreRing];
        if (shore.river || shore.influence <= 0) return distance;
        float reach = shore.reach > 0 ? shore.reach : glm::mix(line, .5f, shore.influence);
        if (ring == kShoreRing) return reach;
        if (ring < kShoreRing) return distance * reach / line;
        return distance + (reach - line) * (1 - glm::smoothstep(line, 80.0f, distance));
    };
    for (int ring = 0; ring < rings; ++ring) {
        for (int c = 0; c < kColumns; ++c) {
            const Column& column = columns[c];
            const Shore& shore = shores[c];
            const float distance = ringDistance(ring, shore), round = glm::smoothstep(0.0f, 200.0f, distance);
            float edgeRadius = glm::length(column.edge);
            float radius = glm::mix(edgeRadius * (1 + distance / half), half * kRounding + distance, round);
            glm::vec2 p = column.edge / edgeRadius * radius;
            const Valley& valley = valleys[c];
            if (valley.influence > 0) {
                const glm::vec2 way = column.edge / edgeRadius;
                const float bends = 7.0f * std::sin(distance / 17.0f) + 5.0f * std::sin(distance / 41.0f);
                p += glm::vec2(-way.y, way.x) * bends * valley.influence * glm::smoothstep(0.0f, 30.0f, distance);
            }
            float height = regional(p, distance) + distantHills(p, distance) +
                           glm::mix(column.correction, column.broad, glm::smoothstep(0.0f, 9.0f, distance)) *
                               (1 - glm::smoothstep(0.0f, 45.0f, distance));
            float moisture = 0;
            if (shore.influence <= 0 || shore.river) {
                if (valley.influence > 0) {
                    // Low banks and a gentle valley side, as inside the map.
                    const float past = std::max(valley.columns - .5f, 0.0f) * half * 8 / kColumns * radius / edgeRadius;
                    const float up = std::max(past - 3.0f, 0.0f);
                    // Soon steep enough to leave any hill beside the valley whole.
                    const float side = valley.level + (river ? MacroTerrain::River::bank(past)
                                                             : .45f * (1 - std::exp(-past / 1.6f)) + .22f * up + .012f * up * up);
                    const float here = 1 - glm::smoothstep(kRiverRun * .7f, kRiverRun * 1.3f, distance);
                    const float begun = glm::smoothstep(0.0f, 6.0f, distance);
                    float shaped = std::min(height, side);
                    // Nor may the bank lie below the water.
                    shaped = std::max(shaped, valley.level + .35f * std::min(past, 1.0f));
                    if (shore.reach > 0)
                        shaped = valley.level - std::max(valley.level - ground.heightAt(column.edge.x, column.edge.y), .12f) *
                                                   (1 - glm::smoothstep(.6f, 1.0f, distance / shore.reach) * 1.5f);
                    height = glm::mix(height, shaped, here * (shore.reach > 0 ? 1.0f : begun));
                    if (shore.reach > 0) moisture = 1 - glm::smoothstep(shore.reach * .8f, shore.reach * .95f, distance);
                }
            } else if (shore.reach > 0) {
                // Bed: from the depth at the edge up to the new waterline, then
                // a low bank until the land beyond takes over.
                float depth = shore.level - ground.heightAt(column.edge.x, column.edge.y);
                float past = distance - shore.reach, t = distance / shore.reach;
                float bank = shore.level + .5f * (1 - std::exp(-std::max(past, 0.0f) * .35f));
                float bed = past < 0 ? shore.level - depth * (1 - t * t) : bank;
                height = glm::mix(bed, std::max(height, bank), glm::smoothstep(0.0f, 14.0f, past));
                // The damp margin narrows with the water at each end of the bay.
                float margin = std::min(shore.reach / 4, 1.0f);
                moisture = glm::clamp(1 - (past - .6f * margin) / (.3f + 2.7f * margin), 0.0f, 1.0f);
            } else {
                height += std::max(shore.level + .3f - height, 0.0f) * shore.influence * glm::smoothstep(0.0f, 2.0f, distance);
            }
            if (!shore.river && shore.influence > 0) // no unexplained drop beyond the water
                height += std::max(shore.level + .3f - height, 0.0f) * shore.influence *
                          glm::smoothstep(shore.reach, shore.reach + 3, distance) * (1 - glm::smoothstep(30.0f, 80.0f, distance));
            add({p.x, height, p.y}, glm::vec3(0), moisture);
        }
    }

    auto triangle = [&](uint32_t a, uint32_t b, uint32_t c) {
        mesh.indices.insert(mesh.indices.end(), {a, b, c});
    };
    // Join the dense edge to the first coarse ring: always advance whichever
    // side's next point comes first around the perimeter.
    for (int e = 0, c = 0; e < edgeCount || c < kColumns;) {
        uint32_t edge = e % edgeCount, ring = firstRing + c % kColumns;
        if (c == kColumns || (e < edgeCount && int64_t(e + 1) * kColumns <= int64_t(c + 1) * edgeCount))
            triangle(edge, uint32_t(++e % edgeCount), ring);
        else
            triangle(edge, firstRing + ++c % kColumns, ring);
    }
    for (int r = 0; r + 1 < rings; ++r) {
        for (int c = 0; c < kColumns; ++c) {
            uint32_t inner = firstRing + r * kColumns, outer = inner + kColumns;
            uint32_t next = (c + 1) % kColumns;
            triangle(inner + c, inner + next, outer + next);
            triangle(inner + c, outer + next, outer + c);
        }
    }

    std::vector<glm::vec3> normals(mesh.vertices.size(), glm::vec3(0));
    for (size_t i = 0; i < mesh.indices.size(); i += 3) {
        const auto& a = mesh.vertices[mesh.indices[i]].position;
        glm::vec3 area = glm::cross(mesh.vertices[mesh.indices[i + 1]].position - a,
                                    mesh.vertices[mesh.indices[i + 2]].position - a);
        for (int k = 0; k < 3; ++k) normals[mesh.indices[i + k]] += area;
    }
    for (size_t i = firstRing; i < normals.size(); ++i) mesh.vertices[i].normal = glm::normalize(normals[i]);

    // Clip each triangle that touches a wet column to its bed, as the lakes
    // inside do. Rings beyond the longest reach are dry.
    auto shoreAt = [&](uint32_t v) -> const Shore& {
        int c = v >= firstRing ? int(v - firstRing) % kColumns
                               : int((int64_t(v) * kColumns + edgeCount / 2) / edgeCount) % kColumns;
        return shores[c];
    };
    for (size_t i = 0; i < mesh.indices.size(); i += 3) {
        std::optional<float> level;
        bool flowing = false;
        glm::vec3 corner[3];
        for (int k = 0; k < 3; ++k) {
            uint32_t v = mesh.indices[i + k];
            corner[k] = mesh.vertices[v].position;
            if (const Shore& shore = shoreAt(v); !level && shore.reach > 0) level = shore.level, flowing = shore.river;
        }
        if (!level || std::max(std::abs(corner[0].x), std::abs(corner[0].z)) > half + (flowing ? kRiverRun * 1.2f : 40)) continue;
        uint32_t first = uint32_t(result.water.vertices.size()), count = 0;
        auto emit = [&](glm::vec3 p) {
            result.water.vertices.push_back({{p.x, *level, p.z}, {0, 1, 0}, {0, 0}, std::max(*level - p.y, 0.0f)});
            ++count;
        };
        for (int k = 0; k < 3; ++k) {
            glm::vec3 a = corner[k], b = corner[(k + 1) % 3];
            if (a.y < *level) emit(a);
            if ((a.y < *level) != (b.y < *level)) emit(a + (b - a) * ((*level - a.y) / (b.y - a.y)));
        }
        for (uint32_t k = 1; k + 1 < count; ++k)
            result.water.indices.insert(result.water.indices.end(), {first, first + k, first + k + 1});
    }
    return result;
}
} // namespace TerrainSurround
