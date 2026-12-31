#include "render/PlantGeometry.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace {
void require(bool value, const std::string& message) {
    if (!value) throw std::runtime_error(message);
}

struct Shape {
    float height = 0, radius = 0, area = 0, solidOut = 0, solid = 0;
    size_t triangles = 0;
};

Shape check(const Mesh::Geometry& mesh, const std::string& name, bool purple) {
    Shape shape;
    require(!mesh.indices.empty() && mesh.indices.size() % 3 == 0, name + ": whole triangles");
    for (const auto& v : mesh.vertices) {
        require(std::isfinite(v.position.x + v.position.y + v.position.z), name + ": finite");
        require(std::abs(glm::length(v.normal) - 1.0f) < 1e-3f, name + ": unit normals");
        require(v.uv.x >= 0 && v.uv.x <= 1 && (v.uv.y == 0 || v.uv.y == 1), name + ": light terms in range");
        // Plants must stay a natural green or brown, and below what white
        // paint reflects: there is no texture to bring them down.
        require(v.color.r > 0 && v.color.g < (purple ? 0.55f : 0.35f) && v.color.b < (purple ? v.color.r + v.color.g : v.color.g), name + ": natural colour");
        require(v.position.y > -0.02f, name + ": rooted at the ground");
        shape.height = std::max(shape.height, v.position.y);
        shape.radius = std::max(shape.radius, std::hypot(v.position.x, v.position.z));
    }
    for (size_t i = 0; i < mesh.indices.size(); i += 3) {
        const auto &a = mesh.vertices.at(mesh.indices[i]), &b = mesh.vertices.at(mesh.indices[i + 1]),
                   &c = mesh.vertices.at(mesh.indices[i + 2]);
        glm::vec3 n = glm::cross(b.position - a.position, c.position - a.position);
        float area = 0.5f * glm::length(n);
        if (a.uv.y > 0.5f) shape.area += area * 0.5f;  // sheets are wound both ways
        else {
            shape.solid += area;
            if (glm::dot(n, a.normal + b.normal + c.normal) >= 0) shape.solidOut += area;
        }
    }
    shape.triangles = mesh.indices.size() / 3;
    // Solid parts are drawn one way only, so must face outwards.
    require(shape.solidOut >= shape.solid * 0.97f, name + ": solid parts face outwards");
    return shape;
}

template <int kLevels>
void family(Mesh::Geometry (*build)(int, int), int variants, const std::string& name, const size_t (&budget)[kLevels],
            float maxRadius, float maxHeight, bool purple = false, float minHeight = 0.4f) {
    for (int variant = 0; variant < variants; ++variant) {
        Shape shapes[kLevels];
        for (int lod = 0; lod < kLevels; ++lod) {
            std::string label = name + " " + std::to_string(variant) + " level " + std::to_string(lod);
            auto mesh = build(variant, lod), again = build(variant, lod);
            require(mesh.indices == again.indices && mesh.vertices.size() == again.vertices.size() &&
                        mesh.vertices.back().position == again.vertices.back().position, label + ": repeatable");
            shapes[lod] = check(mesh, label, purple);
            const Shape& s = shapes[lod];
            std::cout << label << ": " << s.triangles << " triangles, height " << s.height << ", radius "
                      << s.radius << ", leaf area " << s.area << std::endl;
            require(s.triangles <= budget[lod], label + ": within its triangle budget");
            require(s.radius < maxRadius && s.height < maxHeight && s.height > minHeight, label + ": expected size");
            // Swapping levels must not change the plant's outline or density.
            require(std::abs(s.height - shapes[0].height) < 0.15f, label + ": keeps its height");
            require(std::abs(s.radius - shapes[0].radius) < 0.15f, label + ": keeps its width");
            require(s.area > shapes[0].area * 0.6f && s.area < shapes[0].area * 1.5f, label + ": keeps its density");
        }
    }
}
}  // namespace

int main() {
    family(PlantGeometry::shrub, PlantGeometry::kShrubVariants, "shrub", {10500, 5500, 2200}, 0.95f, 1.35f);
    family(PlantGeometry::reeds, PlantGeometry::kReedVariants, "reeds", {1000, 400, 200}, 0.85f, 1.35f);
    static_assert(PlantGeometry::kHedgeLodCount == 5 && PlantGeometry::kLodCount == 3);
    family(PlantGeometry::hedge, PlantGeometry::kHedgeVariants, "hedge", {14000, 6000, 2400, 1000, 450}, 1.5f, 1.45f);
    // Lilies lie flat, facing up, and cover as much water at every level of detail.
    for (int variant = 0; variant < PlantGeometry::kLilyVariants; ++variant) {
        float closest = 0;
        for (int lod = 0; lod < PlantGeometry::kLodCount; ++lod) {
            const std::string label = "lilies " + std::to_string(variant) + " level " + std::to_string(lod);
            const auto mesh = PlantGeometry::lilies(variant, lod);
            const size_t budget[] = {420, 220, 110};
            require(mesh.indices.size() / 3 <= budget[lod], label + ": within its triangle budget");
            float cover = 0;
            for (const auto& v : mesh.vertices) {
                require(std::hypot(v.position.x, v.position.z) < PlantGeometry::kLilyRadius + 0.01f, label + ": within its radius");
                require(v.position.y > 0.001f && v.position.y < 0.12f, label + ": on the water, not under it");
            }
            for (size_t i = 0; i < mesh.indices.size(); i += 3) {
                const auto &a = mesh.vertices[mesh.indices[i]], &b = mesh.vertices[mesh.indices[i + 1]], &c = mesh.vertices[mesh.indices[i + 2]];
                if (a.uv.y > 0.5f) continue;  // a petal
                const float up = glm::cross(b.position - a.position, c.position - a.position).y;
                require(up > 0, label + ": leaves face up");
                cover += up * 0.5f;
            }
            if (lod == 0) closest = cover;
            require(cover > closest * 0.7f && cover < closest * 1.3f, label + ": keeps its cover");
        }
    }
    // Two variants of each, some with flowers that are not green.
    static int kind = 0;
    struct Limits { const char* name; float height, least; bool flowers; };
    static const Limits kKinds[] = {{"nettle", 0.75f, 0.4f, false}, {"thistle", 0.75f, 0.4f, true}, {"dock", 0.75f, 0.4f, false},
                                    {"fern", 0.75f, 0.2f, false}, {"cow parsley", 1.1f, 0.8f, true}, {"foxglove", 1.15f, 0.9f, true},
                                    {"bramble", 0.7f, 0.35f, true}};
    static_assert(std::size(kKinds) == PlantGeometry::kWeedVariants / 2);
    for (kind = 0; kind < PlantGeometry::kWeedVariants / 2; ++kind)
        family([](int variant, int lod) { return PlantGeometry::weed(kind * 2 + variant, lod); }, 2, kKinds[kind].name,
               {1800, 900, 450}, 0.80f, kKinds[kind].height, kKinds[kind].flowers, kKinds[kind].least);
}
