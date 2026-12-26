#include "VoxelSurface.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <unordered_map>

namespace VoxelSurface {
namespace {

struct SurfacePoint {
    glm::vec3 position{0.0f};
    glm::vec3 normal{0.0f};
    // UVs use three planar projections. Share vertices within each plane,
    // while all copies keep exactly the same position and smooth normal.
    std::array<uint32_t, 3> output{UINT32_MAX, UINT32_MAX, UINT32_MAX};
};
struct Face {
    glm::ivec3 direction;
    std::array<glm::ivec3, 4> corners;
    int projection;
};
constexpr Face kFaces[] = {
    {{1, 0, 0}, {{{1, 0, 0}, {1, 1, 0}, {1, 1, 1}, {1, 0, 1}}}, 0},
    {{-1, 0, 0}, {{{0, 0, 1}, {0, 1, 1}, {0, 1, 0}, {0, 0, 0}}}, 0},
    {{0, 1, 0}, {{{0, 1, 0}, {0, 1, 1}, {1, 1, 1}, {1, 1, 0}}}, 1},
    {{0, -1, 0}, {{{0, 0, 1}, {0, 0, 0}, {1, 0, 0}, {1, 0, 1}}}, 1},
    {{0, 0, 1}, {{{0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}}}, 2},
    {{0, 0, -1}, {{{1, 0, 0}, {0, 0, 0}, {0, 1, 0}, {1, 1, 0}}}, 2},
};
struct Quad {
    std::array<uint32_t, 4> points;
    int projection;
};

// Each boundary corner lies between eight voxel centres. Average their
// solid/empty edge crossings to round off the staircase, with displacement
// bounded by that one cell. This never samples procedural noise again.
glm::vec3 surfacePosition(const Cells& cells, glm::ivec3 corner, float voxelSize) {
    std::array<bool, 8> solid;
    for (int i = 0; i < 8; ++i)
        solid[i] = cells.contains(corner + glm::ivec3(i & 1, (i >> 1) & 1, (i >> 2) & 1) - 1);
    glm::vec3 crossings(0.0f);
    int count = 0;
    for (int axis = 0; axis < 3; ++axis) {
        int step = 1 << axis;
        for (int i = 0; i < 8; ++i) {
            if ((i & step) || solid[i] == solid[i + step]) continue;
            glm::vec3 p = glm::vec3(i & 1, (i >> 1) & 1, (i >> 2) & 1) - 0.5f;
            p[axis] += 0.5f;
            crossings += p;
            ++count;
        }
    }
    return (glm::vec3(corner) + (count ? crossings / static_cast<float>(count) : glm::vec3(0))) * voxelSize;
}

// The cells come out of a hash set, so their triangles start in scattered
// order and the GPU can reuse almost no vertices between them. Walk from each
// triangle to its neighbours instead (Sander et al. 2007, "Tipsify"), then
// store vertices in the order they are used. The surface itself is unchanged.
void orderForGpu(std::vector<Vertex>& vertices, std::vector<uint32_t>& indices,
                 size_t firstVertex, size_t firstIndex) {
    constexpr uint32_t kCacheSize = 16;
    const uint32_t vertexCount = static_cast<uint32_t>(vertices.size() - firstVertex);
    const uint32_t indexCount = static_cast<uint32_t>(indices.size() - firstIndex);
    std::vector<uint32_t> source(indexCount), users(vertexCount + 1), remaining(vertexCount);
    for (uint32_t i = 0; i < indexCount; ++i) {
        source[i] = indices[firstIndex + i] - static_cast<uint32_t>(firstVertex);
        ++remaining[source[i]];
    }
    for (uint32_t v = 0; v < vertexCount; ++v) users[v + 1] = users[v] + remaining[v];
    std::vector<uint32_t> triangles(indexCount), filled(users.begin(), users.end() - 1);
    for (uint32_t i = 0; i < indexCount; ++i) triangles[filled[source[i]]++] = i / 3;

    std::vector<uint32_t> stamp(vertexCount), newIndex(vertexCount, UINT32_MAX), recent;
    std::vector<bool> done(indexCount / 3);
    std::vector<Vertex> ordered;
    ordered.reserve(vertexCount);
    size_t out = firstIndex;
    uint32_t time = kCacheSize + 1, next = 0;
    for (uint32_t fan = 0; fan < vertexCount;) {
        const size_t ringStart = recent.size();
        for (uint32_t u = users[fan]; u < users[fan + 1]; ++u) {
            const uint32_t triangle = triangles[u];
            if (done[triangle]) continue;
            done[triangle] = true;
            for (uint32_t corner = 0; corner < 3; ++corner) {
                const uint32_t v = source[triangle * 3 + corner];
                if (newIndex[v] == UINT32_MAX) {
                    newIndex[v] = static_cast<uint32_t>(firstVertex + ordered.size());
                    ordered.push_back(vertices[firstVertex + v]);
                }
                indices[out++] = newIndex[v];
                recent.push_back(v);
                --remaining[v];
                if (time - stamp[v] > kCacheSize) stamp[v] = time++;
            }
        }
        // Prefer the oldest neighbour that will still be cached once its
        // own triangles are drawn, then back up, then take the next unused.
        uint32_t best = UINT32_MAX;
        int bestAge = -1;
        for (size_t i = ringStart; i < recent.size(); ++i) {
            const uint32_t v = recent[i];
            if (!remaining[v]) continue;
            const uint32_t age = time - stamp[v];
            const int priority = age + 2 * remaining[v] <= kCacheSize ? static_cast<int>(age) : 0;
            if (priority > bestAge) { bestAge = priority; best = v; }
        }
        while (best == UINT32_MAX && !recent.empty()) {
            if (remaining[recent.back()]) best = recent.back();
            recent.pop_back();
        }
        if (best == UINT32_MAX) {
            while (next < vertexCount && !remaining[next]) ++next;
            best = next;
        }
        fan = best;
    }
    std::copy(ordered.begin(), ordered.end(), vertices.begin() + static_cast<std::ptrdiff_t>(firstVertex));
}

}  // namespace

void appendMesh(std::vector<Vertex>& vertices, std::vector<uint32_t>& indices,
                const Cells& cells, float voxelSize, glm::vec3 color, float uvScale) {
    std::unordered_map<glm::ivec3, uint32_t, CellHash> pointIds;
    std::vector<SurfacePoint> points;
    std::vector<Quad> quads;
    for (glm::ivec3 cell : cells) {
        for (const Face& face : kFaces) {
            if (cells.contains(cell + face.direction)) continue;
            Quad quad{{}, face.projection};
            for (int i = 0; i < 4; ++i) {
                glm::ivec3 corner = cell + face.corners[i];
                auto [it, inserted] = pointIds.try_emplace(corner, static_cast<uint32_t>(points.size()));
                if (inserted) points.push_back({surfacePosition(cells, corner, voxelSize)});
                quad.points[i] = it->second;
            }
            quads.push_back(quad);
        }
    }

    // Area-weighted normals on the rounded geometry, shared across UV seams.
    // Keep both triangles' contributions so non-planar quads shade correctly.
    constexpr int triangles[6] = {0, 1, 2, 0, 2, 3};
    for (const Quad& quad : quads) {
        for (int t = 0; t < 6; t += 3) {
            uint32_t a = quad.points[triangles[t]];
            uint32_t b = quad.points[triangles[t + 1]];
            uint32_t c = quad.points[triangles[t + 2]];
            glm::vec3 n = glm::cross(points[b].position - points[a].position,
                                    points[c].position - points[a].position);
            points[a].normal += n;
            points[b].normal += n;
            points[c].normal += n;
        }
    }
    const size_t firstVertex = vertices.size(), firstIndex = indices.size();
    vertices.reserve(vertices.size() + points.size() * 2);
    indices.reserve(indices.size() + quads.size() * 6);
    for (const Quad& quad : quads) {
        for (int corner : triangles) {
            SurfacePoint& point = points[quad.points[corner]];
            uint32_t& index = point.output[quad.projection];
            if (index == UINT32_MAX) {
                index = static_cast<uint32_t>(vertices.size());
                glm::vec3 p = point.position;
                glm::vec2 uv = quad.projection == 0 ? glm::vec2(p.y, p.z)
                             : quad.projection == 1 ? glm::vec2(p.x, p.z) : glm::vec2(p.x, p.y);
                float len2 = glm::dot(point.normal, point.normal);
                glm::vec3 normal = len2 > 1e-20f ? point.normal / std::sqrt(len2) : glm::vec3(0, 1, 0);
                // The procedural texture supplies leaf/bark variation. Flat
                // random tint per voxel would reintroduce the visible grid.
                vertices.push_back({p, normal, color, uv * uvScale});
            }
            indices.push_back(index);
        }
    }
    orderForGpu(vertices, indices, firstVertex, firstIndex);
}

}  // namespace VoxelSurface
