#include "render/Buildings.h"
#include "render/Countryside.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>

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
    const glm::vec3 sunlight(-0.45f, -0.55f, -0.8f);
    const Land land = build(surround, kHalf, 7331, sunlight), again = build(surround, kHalf, 7331, sunlight),
               other = build(surround, kHalf, 42, sunlight);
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
        require(v.uv.x >= 0 && v.uv.x <= 1 && (v.uv.y == Buildings::kMasonry || (v.uv.y >= 0 && v.uv.y <= 0.5f)), "light terms in range");
        // Crowns lean over the clear strip, but never reach the map.
        require(std::max(std::abs(v.position.x), std::abs(v.position.z)) > kHalf + 7.0f, "nothing reaches the map");
        require(std::hypot(v.position.x, v.position.z) < kFurthest + 8.0f, "nothing stands beyond the haze");
    }
    require(!land.farms.empty() && land.village, "there are farms and a village");
    size_t masonry = 0;
    for (const Vertex& v : land.mesh.vertices) masonry += v.uv.y == Buildings::kMasonry;
    require(masonry > 1000 && masonry < 30000, "buildings are there, and simple");
    require(!surround.water.vertices.empty(), "the lake carries on");
    for (size_t i = 0; i < land.mesh.vertices.size(); i += 401)
        for (const auto& w : surround.water.vertices)
            require(glm::distance(glm::vec2(land.mesh.vertices[i].position.x, land.mesh.vertices[i].position.z),
                                  glm::vec2(w.position.x, w.position.z)) > 0.5f,
                    "nothing grows in the lake");

    // Shade lies under the plants and down-sun of them, never on the map, and
    // fades out before the edge of the picture, which is stretched outwards.
    require(land.shade.size() == size_t(kShadeSide) * kShadeSide * 4 && land.shade == again.shade, "shade is baked once");
    size_t shaded = 0;
    double downSun = 0.0, upSun = 0.0;
    auto sunAt = [&](glm::vec2 p) {
        glm::ivec2 c((p / kShadeWidth + 0.5f) * float(kShadeSide));
        c = glm::clamp(c, 0, kShadeSide - 1);
        return land.shade[(size_t(c.y) * kShadeSide + c.x) * 4];
    };
    for (int z = 0; z < kShadeSide; ++z)
        for (int x = 0; x < kShadeSide; ++x) {
            const uint8_t* texel = &land.shade[(size_t(z) * kShadeSide + x) * 4];
            if (texel[0] == 255 && texel[1] == 255 && texel[2] == 255) continue;
            glm::vec2 p = (glm::vec2(x, z) + 0.5f) * (kShadeWidth / kShadeSide) - kShadeWidth * 0.5f;
            require(std::max(std::abs(p.x), std::abs(p.y)) > kHalf, "no baked shade on the map");
            require(x > 0 && z > 0 && x < kShadeSide - 1 && z < kShadeSide - 1, "the picture's edge is clear");
            ++shaded;
        }
    require(shaded > 40000 && shaded < size_t(kShadeSide) * kShadeSide / 3, "some of the land is shaded");
    const glm::vec2 away = glm::normalize(glm::vec2(sunlight.x, sunlight.z)) * 3.0f;
    for (size_t i = 0; i < land.mesh.vertices.size(); i += 97) {
        glm::vec2 p(land.mesh.vertices[i].position.x, land.mesh.vertices[i].position.z);
        downSun += sunAt(p + away);
        upSun += sunAt(p - away);
    }
    require(downSun < upSun * 0.9, "shadows fall away from the sun");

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
    std::ifstream ground(SHADER_ROOT "/basic.frag");
    std::stringstream groundText;
    groundText << ground.rdbuf();
    require(kShadeWidth == 768.0f && groundText.str().find("kCountrysideShadeWidth = 768.0") != std::string::npos,
            "basic.frag stretches the shade differently");
    for (const char* shared : {"vec2(62.0, 44.0)", "offset * 0.37", "0.891 * p.x + 0.454 * p.y", "8.0 * sin(p.yx * 0.023 + vec2(0.7, 2.1))",
                               "374761393u", "668265263u", "2147483647u", "1274126177u"})
        require(shader.find(shared) != std::string::npos, "fields.glsl and Countryside.cpp differ");
}
