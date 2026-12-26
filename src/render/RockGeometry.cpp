#include "RockGeometry.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <random>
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

float fractal(glm::vec3 p, int octaves) {
    float sum = 0.0f, weight = 0.5f, total = 0.0f;
    for (int i = 0; i < octaves; ++i, p *= 2.03f, weight *= 0.5f) {
        sum += noise(p) * weight;
        total += weight;
    }
    return sum / total;
}

// The solid itself: one radius for each direction from the centre.
struct Body {
    struct Cut {
        glm::vec3 normal;
        float distance;
    };
    std::vector<Cut> faces;    // the fracture planes that bound it
    std::vector<Cut> ledges;   // beyond each, a slab of the surface is missing
    float sharpness, ledgeDepth, roughness;
    glm::vec3 stretch, offset;

    explicit Body(int variant) {
        std::mt19937 rng(uint32_t(variant) * 9973u + 17u);
        auto between = [&](float low, float high) {
            return std::uniform_real_distribution<float>(low, high)(rng);
        };
        const bool scree = variant >= RockGeometry::kVariants / 2;
        const int count = scree ? 13 : 17;
        offset = glm::vec3(between(0, 90), between(0, 90), between(0, 90));
        const float turn = between(0.0f, 2.0f * kPi);
        for (int i = 0; i < count; ++i) {
            // Evenly spread, then jittered well off the even spacing.
            float y = 1.0f - 2.0f * (i + 0.5f) / count, angle = turn + i * 2.39996f;
            float r = std::sqrt(1.0f - y * y);
            glm::vec3 n(r * std::cos(angle), y, r * std::sin(angle));
            n += glm::vec3(between(-1, 1), between(-1, 1), between(-1, 1)) * 0.42f;
            // A few deep cuts make the large flat faces.
            float distance = i % 4 == 1 ? between(0.70f, 0.80f) : between(0.82f, 1.00f);
            faces.push_back({glm::normalize(n), distance});
        }
        // Rock splits along its bedding, so the ledges are nearly parallel.
        glm::vec3 bedding = glm::normalize(glm::vec3(between(-0.6f, 0.6f), 1.0f, between(-0.6f, 0.6f)));
        for (int i = 0; i < 3; ++i) {
            glm::vec3 n = i < 2 ? bedding : glm::vec3(std::cos(turn), 0.25f, std::sin(turn));
            n += glm::vec3(between(-1, 1), between(-1, 1), between(-1, 1)) * 0.12f;
            ledges.push_back({glm::normalize(n), 0.10f + 0.24f * i + between(-0.06f, 0.06f)});
        }
        ledges[2].distance = between(0.15f, 0.40f);
        sharpness = scree ? 90.0f : 55.0f;
        ledgeDepth = scree ? 0.090f : 0.080f;
        roughness = scree ? 0.035f : 0.045f;
        stretch = glm::vec3(between(0.98f, 1.12f), between(0.90f, 1.04f), between(0.90f, 1.04f));
        if (scree) stretch *= glm::vec3(1.08f, 0.72f, 1.02f);
    }

    glm::vec3 point(glm::vec3 direction) const {
        // A high power mean over the planes: flat faces that meet in an edge
        // rounded by a few centimetres.
        float sum = 0.0f;
        for (const Cut& face : faces)
            sum += std::pow(std::max(glm::dot(direction, face.normal) / face.distance, 0.0f), sharpness);
        float radius = std::min(std::pow(sum, -1.0f / sharpness), 1.08f);
        glm::vec3 p = direction * radius;
        for (const Cut& ledge : ledges) {
            // The break wanders instead of following a ruled line.
            float beyond = glm::dot(p, ledge.normal) - ledge.distance + (fractal(p * 2.6f + offset, 2) - 0.5f) * 0.22f;
            radius *= 1.0f - ledgeDepth * glm::smoothstep(-0.03f, 0.03f, beyond);
        }
        radius *= 1.0f + roughness * (fractal(p * 2.1f + offset, 3) - 0.5f) * 2.0f;
        radius *= 1.0f + 0.030f * (fractal(p * 7.5f + offset, 2) - 0.5f) * 2.0f;
        return direction * radius * stretch;
    }

    glm::vec3 normal(glm::vec3 direction, float step) const {
        glm::vec3 other = std::abs(direction.y) < 0.9f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0);
        glm::vec3 a = glm::normalize(glm::cross(other, direction)), b = glm::cross(direction, a);
        auto at = [&](glm::vec3 to) { return point(glm::normalize(direction + to * step)); };
        return glm::normalize(glm::cross(at(a) - at(-a), at(b) - at(-b)));
    }
};

struct Sphere {
    std::vector<glm::vec3> points;
    std::vector<std::array<uint32_t, 3>> faces;

    explicit Sphere(int subdivisions) {
        const float t = (1.0f + std::sqrt(5.0f)) / 2.0f;
        for (glm::vec3 p : {glm::vec3(-1, t, 0), {1, t, 0}, {-1, -t, 0}, {1, -t, 0}, {0, -1, t}, {0, 1, t},
                            {0, -1, -t}, {0, 1, -t}, {t, 0, -1}, {t, 0, 1}, {-t, 0, -1}, {-t, 0, 1}})
            points.push_back(glm::normalize(p));
        faces = {{0, 11, 5}, {0, 5, 1}, {0, 1, 7}, {0, 7, 10}, {0, 10, 11}, {1, 5, 9}, {5, 11, 4},
                 {11, 10, 2}, {10, 7, 6}, {7, 1, 8}, {3, 9, 4}, {3, 4, 2}, {3, 2, 6}, {3, 6, 8},
                 {3, 8, 9}, {4, 9, 5}, {2, 4, 11}, {6, 2, 10}, {8, 6, 7}, {9, 8, 1}};
        for (int level = 0; level < subdivisions; ++level) {
            std::map<std::pair<uint32_t, uint32_t>, uint32_t> middles;
            auto middle = [&](uint32_t a, uint32_t b) {
                auto [it, added] = middles.try_emplace(std::minmax(a, b), uint32_t(points.size()));
                if (added) points.push_back(glm::normalize(points[a] + points[b]));
                return it->second;
            };
            std::vector<std::array<uint32_t, 3>> finer;
            for (auto [a, b, c] : faces) {
                uint32_t ab = middle(a, b), bc = middle(b, c), ca = middle(c, a);
                finer.insert(finer.end(), {{a, ab, ca}, {ab, b, bc}, {ca, bc, c}, {ab, bc, ca}});
            }
            faces = std::move(finer);
        }
    }
};
}  // namespace

Mesh::Geometry RockGeometry::boulder(int variant, int lod, float inset) {
    // Grey gritstone, warm sandstone and darker damp stone, relative to the
    // ground's rock: loose boulders are cleaner and paler than bedrock.
    static const glm::vec3 tints[] = {
        {1.50f, 1.46f, 1.40f}, {1.32f, 1.30f, 1.27f}, {1.62f, 1.53f, 1.38f}, {1.42f, 1.41f, 1.40f},
        {1.56f, 1.42f, 1.22f}};
    const glm::vec3 tint = tints[variant % 5];
    const Body body(variant);
    const int subdivisions = std::max(4 - lod, 1);
    const Sphere sphere(subdivisions);
    // Slopes measured across about one triangle, so no level shows detail in
    // its lighting that its shape cannot hold.
    const float step = 0.55f / float(1 << subdivisions);
    // Some stones have hardly any moss, others are well covered.
    const float mossy = 0.35f + 0.40f * hash(variant, 7, 3);

    Mesh::Geometry mesh;
    mesh.vertices.reserve(sphere.points.size());
    for (const glm::vec3& direction : sphere.points) {
        glm::vec3 p = body.point(direction), n = body.normal(direction, step);
        // Hollow where the surface lies inside the average of its surroundings.
        float around = 0.0f;
        for (int i = 0; i < 6; ++i) {
            float angle = i * kPi / 3.0f;
            glm::vec3 other = std::abs(direction.y) < 0.9f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0);
            glm::vec3 a = glm::normalize(glm::cross(other, direction)), b = glm::cross(direction, a);
            around += glm::length(body.point(glm::normalize(direction + (a * std::cos(angle) + b * std::sin(angle)) * 0.13f)));
        }
        float hollow = glm::clamp((around / 6.0f - glm::length(p)) * 14.0f, -1.0f, 1.0f);
        float patch = fractal(p * 2.4f + body.offset * 1.7f, 3);
        float moss = glm::smoothstep(0.20f, 1.10f, n.y + (patch - 0.5f) * 2.2f + std::max(hollow, 0.0f) * 0.6f) * mossy;
        float open = glm::clamp(0.80f - 0.45f * hollow, 0.35f, 1.0f);
        // Worn corners are paler, and broad stains cross the faces.
        glm::vec3 color = tint * (1.0f - 0.18f * hollow) * (0.84f + 0.32f * fractal(p * 1.3f + body.offset * 2.3f, 2));
        mesh.vertices.push_back({p * inset, n, color, {open, moss}});
    }
    for (const auto& face : sphere.faces) mesh.indices.insert(mesh.indices.end(), face.begin(), face.end());
    return mesh;
}

float RockGeometry::inscribedRadius(const Mesh::Geometry& mesh) {
    constexpr int kDirections = 64;
    float radius = std::numeric_limits<float>::max();
    for (int i = 0; i < kDirections; ++i) {
        float angle = 2.0f * kPi * i / kDirections, reach = 0.0f;
        for (const Vertex& v : mesh.vertices)
            reach = std::max(reach, v.position.x * std::cos(angle) + v.position.z * std::sin(angle));
        radius = std::min(radius, reach);
    }
    return radius;
}
