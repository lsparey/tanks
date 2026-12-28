#include "render/RockGeometry.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
void require(bool value, const std::string& message) {
    if (!value) throw std::runtime_error(message);
}

// How far the surface reaches along a ray from the centre.
float reach(const Mesh::Geometry& mesh, glm::vec3 direction) {
    float nearest = 0;
    for (size_t i = 0; i < mesh.indices.size(); i += 3) {
        glm::vec3 a = mesh.vertices[mesh.indices[i]].position, b = mesh.vertices[mesh.indices[i + 1]].position,
                  c = mesh.vertices[mesh.indices[i + 2]].position;
        glm::vec3 n = glm::cross(b - a, c - a);
        float facing = glm::dot(n, direction);
        if (facing <= 0) continue;
        glm::vec3 p = direction * (glm::dot(n, a) / facing);
        const float edge = -1e-4f * glm::dot(n, n);
        if (glm::dot(glm::cross(b - a, p - a), n) >= edge && glm::dot(glm::cross(c - b, p - b), n) >= edge &&
            glm::dot(glm::cross(a - c, p - c), n) >= edge)
            nearest = std::max(nearest, glm::length(p));
    }
    return nearest;
}
}  // namespace

int main() {
    using namespace RockGeometry;
    const size_t triangles[kLodCount] = {5120, 1280, 320, 80};
    for (int variant = 0; variant < kVariants; ++variant) {
        float fullRadius = 0;
        const auto proxy = boulder(variant, kProxyLod, 0.86f);
        for (int lod = 0; lod < kLodCount; ++lod) {
            const std::string name = "boulder " + std::to_string(variant) + " level " + std::to_string(lod);
            const auto mesh = boulder(variant, lod), again = boulder(variant, lod);
            require(mesh.indices.size() == triangles[lod] * 3, name + ": triangle count");
            require(mesh.vertices.back().position == again.vertices.back().position, name + ": repeatable");
            float top = 0, widest = 0;
            for (const Vertex& v : mesh.vertices) {
                require(std::abs(glm::length(v.normal) - 1.0f) < 1e-3f, name + ": unit normals");
                require(v.uv.x >= 0 && v.uv.x <= 1 && v.uv.y >= 0 && v.uv.y <= 1, name + ": light terms in range");
                require(glm::dot(v.normal, v.position) > 0, name + ": normals face outwards");
                top = std::max(top, v.position.y);
                widest = std::max(widest, glm::length(v.position));
            }
            for (size_t i = 0; i < mesh.indices.size(); i += 3) {
                const Vertex &a = mesh.vertices[mesh.indices[i]], &b = mesh.vertices[mesh.indices[i + 1]],
                             &c = mesh.vertices[mesh.indices[i + 2]];
                require(glm::dot(glm::cross(b.position - a.position, c.position - a.position), a.position) > 0,
                        name + ": triangles face outwards");
            }
            const float inscribed = inscribedRadius(mesh);
            std::cout << name << ": top " << top << ", widest " << widest << ", inscribed " << inscribed << std::endl;
            // Culling, shell hits and collision assume about these sizes.
            require(widest < 1.3f && top > 0.4f && top < 1.1f, name + ": expected size");
            require(inscribed > 0.6f && inscribed < 1.1f, name + ": solid footprint");
            if (lod == 0) fullRadius = inscribed;
            require(std::abs(inscribed - fullRadius) < 0.12f, name + ": keeps its size");

            // The ray-traced stand-in must be inside every level that is drawn
            // as a boulder, or the boulder shadows itself in blotches.
            if (lod == kStoneLod) continue;
            for (int i = 0; i < 150; ++i) {
                float y = 1 - 2 * (i + 0.5f) / 150, r = std::sqrt(1 - y * y), angle = i * 2.39996f;
                glm::vec3 direction(r * std::cos(angle), y, r * std::sin(angle));
                require(reach(proxy, direction) < reach(mesh, direction) - 0.02f, name + ": contains its stand-in");
            }
        }
    }
}
