#include "render/Countryside.h"

#include <cmath>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
}  // namespace

int main() {
    using namespace Countryside;
    constexpr float kHalf = 90.0f;
    TerrainSurface hills(HeightmapGenerator::generateHills(257, kHalf * 2, 2.2f, 7331));
    // A lake cut off by one side of the map carries on outside it.
    auto lake = [&](float x, float z) {
        return x > 89.0f && std::abs(z) < 20.0f ? std::optional(hills.heightAt(x, z) + 0.8f) : std::nullopt;
    };
    const auto surround = TerrainSurround::build(hills, 7331, nullptr, lake);
    const Land land = build(surround, kHalf, 7331), again = build(surround, kHalf, 7331), other = build(surround, kHalf, 42);
    std::cout << land.trees << " trees, " << land.hedge << " m of hedge, " << land.mesh.indices.size() / 3
              << " triangles, " << land.chunks.size() << " chunks\n";
    require(land.trees > 1000 && land.hedge > 4000, "the land has woods and hedges");
    require(land.mesh.indices.size() / 3 < 1600000, "triangle budget");
    require(land.mesh.vertices.size() == again.mesh.vertices.size() &&
                land.mesh.vertices.back().position == again.mesh.vertices.back().position,
            "the same seed plants the same land");
    require(land.mesh.vertices.size() != other.mesh.vertices.size(), "another seed differs");

    for (const Vertex& v : land.mesh.vertices) {
        require(std::isfinite(v.position.x + v.position.y + v.position.z), "finite positions");
        require(std::abs(glm::length(v.normal) - 1.0f) < 1e-3f, "unit normals");
        require(v.uv.x >= 0 && v.uv.x <= 1 && v.uv.y >= 0 && v.uv.y <= 0.5f, "light terms in range");
        // Crowns lean over the clear strip, but never reach the map.
        require(std::max(std::abs(v.position.x), std::abs(v.position.z)) > kHalf + 7.0f, "nothing reaches the map");
        require(std::hypot(v.position.x, v.position.z) < kFurthest + 8.0f, "nothing stands beyond the haze");
    }
    require(!surround.water.vertices.empty(), "the lake carries on");
    for (size_t i = 0; i < land.mesh.vertices.size(); i += 401)
        for (const auto& w : surround.water.vertices)
            require(glm::distance(glm::vec2(land.mesh.vertices[i].position.x, land.mesh.vertices[i].position.z),
                                  glm::vec2(w.position.x, w.position.z)) > 0.5f,
                    "nothing grows in the lake");

    uint32_t next = 0;
    for (const Chunk& chunk : land.chunks) {
        require(chunk.firstIndex == next && chunk.indexCount > 0, "chunks follow on from each other");
        next += chunk.indexCount;
        for (uint32_t i = chunk.firstIndex; i < next; i += 7)
            require(glm::distance(land.mesh.vertices[land.mesh.indices[i]].position, chunk.center) <= chunk.radius + 1e-2f,
                    "chunk bounds hold their plants");
    }
    require(next == land.mesh.indices.size(), "chunks cover the whole mesh");

    // The shader paints fields with the same numbers, or hedges would cross them.
    std::ifstream file(SHADER_ROOT "/fields.glsl");
    std::stringstream text;
    text << file.rdbuf();
    const std::string shader = text.str();
    for (const char* shared : {"vec2(62.0, 44.0)", "offset * 0.37", "0.891 * p.x + 0.454 * p.y", "8.0 * sin(p.yx * 0.023 + vec2(0.7, 2.1))",
                               "374761393u", "668265263u", "2147483647u", "1274126177u"})
        require(shader.find(shared) != std::string::npos, "fields.glsl and Countryside.cpp differ");
}
