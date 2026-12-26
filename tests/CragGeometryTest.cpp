#include "render/CragGeometry.h"

#include <chrono>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

// A gentle field with one long bank across it, `steep` metres up per metre.
CragGeometry::Ground bank(float steep) {
    CragGeometry::Ground ground;
    ground.halfSize = 40.0f;
    auto height = [steep](float x, float z) {
        float edge = z + 2.0f * std::sin(x * 0.15f);
        return glm::clamp(edge * steep, -4.0f, 4.0f) + 0.02f * x;
    };
    ground.height = height;
    ground.normal = [height](float x, float z) {
        const float e = 0.3f;
        return glm::normalize(glm::vec3(height(x - e, z) - height(x + e, z), 2 * e, height(x, z - e) - height(x, z + e)));
    };
    ground.bare = [](float, float) { return 1.0f; };
    ground.allowed = [](glm::vec2, float) { return true; };
    return ground;
}
}  // namespace

int main() {
    using namespace CragGeometry;
    Ground ground = bank(1.4f);
    const auto start = std::chrono::steady_clock::now();
    const Crags crags = build(ground, 42), again = build(ground, 42);
    std::cout << crags.ledges << " ledges, " << crags.mesh.indices.size() / 3 << " triangles, " << crags.fallen.size()
              << " fallen; two builds took "
              << std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() << " ms\n";
    require(crags.ledges > 60, "a long steep bank is covered in ledges");
    require(crags.mesh.vertices.size() == again.mesh.vertices.size() &&
                crags.mesh.vertices.back().position == again.mesh.vertices.back().position,
            "the same seed builds the same rock");
    require(crags.mesh.indices.size() / 3 < size_t(crags.ledges) * 700, "triangle budget");

    int proud = 0;
    for (const Vertex& v : crags.mesh.vertices) {
        require(std::isfinite(v.position.x + v.position.y + v.position.z), "finite positions");
        require(std::abs(glm::length(v.normal) - 1.0f) < 1e-3f, "unit normals");
        require(v.uv.x >= 0 && v.uv.x <= 1 && v.uv.y >= 0 && v.uv.y <= 1, "light terms in range");
        // Measured square to the slope, so a ledge never looms over the ground.
        float above = (v.position.y - ground.height(v.position.x, v.position.z)) *
                      ground.normal(v.position.x, v.position.z).y;
        require(above < 1.3f, "ledges stay close to the hillside");
        proud += above > 0.05f;
    }
    require(proud > int(crags.mesh.vertices.size() / 4), "ledges stand out of the ground");

    // Seen from the front, the triangles that show are the ones facing out.
    float toward = 0, away = 0;
    for (size_t i = 0; i < crags.mesh.indices.size(); i += 3) {
        const Vertex &a = crags.mesh.vertices[crags.mesh.indices[i]], &b = crags.mesh.vertices[crags.mesh.indices[i + 1]],
                     &c = crags.mesh.vertices[crags.mesh.indices[i + 2]];
        float facing = -glm::cross(b.position - a.position, c.position - a.position).z;  // downhill is -z
        (facing > 0 ? toward : away) += std::abs(facing);
    }
    require(toward > away * 4, "faces point away from the hillside");

    uint32_t next = 0;
    for (const Chunk& chunk : crags.chunks) {
        require(chunk.firstIndex == next && chunk.indexCount > 0, "chunks follow on from each other");
        next += chunk.indexCount;
        for (uint32_t i = chunk.firstIndex; i < next; ++i)
            require(glm::distance(crags.mesh.vertices[crags.mesh.indices[i]].position, chunk.center) <= chunk.radius + 1e-3f,
                    "chunk bounds hold their stone");
    }
    require(next == crags.mesh.indices.size(), "chunks cover the whole mesh");

    require(!crags.fallen.empty(), "some blocks have fallen");
    for (const FallenBlock& block : crags.fallen)
        require(ground.normal(block.position.x, block.position.y).y > 0.6f && block.position.y < 2.0f,
                "fallen blocks lie below the face");
    require(glm::dot(crags.downhill, glm::vec2(0, -1)) > 0.8f, "the view looks at the face from below");

    // Anything a tank can climb is left alone, and so is soil and reserved ground.
    require(build(bank(0.7f), 42).ledges == 0, "no ledges where tanks can drive");
    Ground soil = ground;
    soil.bare = [](float, float) { return 0.0f; };
    require(build(soil, 42).ledges == 0, "no ledges on soil");
    Ground reserved = ground;
    reserved.allowed = [](glm::vec2 at, float radius) { return at.x - radius > 0.0f; };
    const Crags half = build(reserved, 42);
    require(half.ledges > 0 && half.ledges < crags.ledges * 0.7f, "ledges keep out of reserved ground");
}
