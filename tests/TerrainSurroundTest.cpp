#include "scene/TerrainSurround.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void check(const TerrainSurface& ground, const TerrainGenerator::MeshData& mesh) {
    const auto& hm = ground.heightmap();
    const float half = hm.worldSize * .5f;
    size_t edge = 0;
    float highest = -1e9f, lowest = 1e9f, outer = 0;
    for (const auto& v : mesh.vertices) {
        const auto& p = v.position;
        require(std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z), "non-finite surround vertex");
        require(std::abs(glm::length(v.normal) - 1) < 1e-4f && v.normal.y > 0, "bad surround normal");
        float square = std::max(std::abs(p.x), std::abs(p.z));
        require(square >= half, "surround enters the playable ground");
        if (square == half) {
            ++edge;
            require(p.y == ground.heightAt(p.x, p.z), "surround does not meet the terrain edge");
        }
        highest = std::max(highest, p.y); lowest = std::min(lowest, p.y);
        outer = std::max(outer, std::hypot(p.x, p.z));
    }
    require(edge == size_t(hm.resolution - 1) * 4, "surround must share every edge vertex");
    require(std::abs(outer - TerrainSurround::kOuterRadius) < .1f, "surround stops short of the horizon");
    require(highest < 110 && lowest > -40, "surround relief is out of proportion");

    // Upward winding, and no cracks: every triangle edge is shared except the
    // inner (terrain) and outermost rims.
    std::map<std::pair<uint32_t, uint32_t>, int> uses;
    for (size_t i = 0; i < mesh.indices.size(); i += 3) {
        uint32_t t[]{mesh.indices[i], mesh.indices[i + 1], mesh.indices[i + 2]};
        auto a = mesh.vertices.at(t[0]).position, b = mesh.vertices.at(t[1]).position, c = mesh.vertices.at(t[2]).position;
        require(glm::cross(b - a, c - a).y > 0, "surround triangle faces down");
        for (int k = 0; k < 3; ++k) ++uses[std::minmax(t[k], t[(k + 1) % 3])];
    }
    size_t open = 0;
    for (const auto& [pair, count] : uses) {
        require(count <= 2, "overlapping surround triangles");
        open += count == 1;
    }
    require(open == edge + TerrainSurround::kColumns, "crack inside the surround");
}
} // namespace

// Given 0 or 1, every other seed, so the two halves can run side by side; otherwise all.
int main(int argc, char** argv) {
    const int half = argc > 1 ? std::stoi(argv[1]) : -1;
    int turn = 0;
    auto dry = [](float, float) { return std::optional<float>(); };
    for (int resolution : {256, 257, 513}) {
        TerrainSurface hills(HeightmapGenerator::generateHills(resolution, 180, 2.2f, 7331));
        check(hills, TerrainSurround::build(hills, 7331, nullptr, dry).ground);
    }
    // Every landform, on raw macro ground: the continuation must also join
    // smoothly, without a step just outside the edge.
    for (uint32_t seed : TerrainGenerator::kRegressionSeeds) {
        if (half >= 0 && turn++ % 2 != half) continue;
        MacroTerrain::Settings macro;
        macro.landform = MacroTerrain::Landform::Mixed;
        macro.drainageBend = 10;
        TerrainSurface ground(MacroTerrain::generate(257, 180, seed, macro).crop());
        auto built = TerrainSurround::build(ground, seed, &macro, dry);
        const auto& mesh = built.ground;
        require(built.water.indices.empty(), "dry map gained water");
        check(ground, mesh);
        for (const auto& v : mesh.vertices) {
            float square = std::max(std::abs(v.position.x), std::abs(v.position.z));
            if (square > 90 && square < 92)
                require(std::abs(v.position.y - ground.heightAt(v.position.x, v.position.z)) < 3, "step at the terrain edge");
        }
        auto again = TerrainSurround::build(ground, seed, &macro, dry).ground;
        for (size_t i = 0; i < mesh.vertices.size(); ++i)
            require(mesh.vertices[i].position == again.vertices[i].position, "surround is not deterministic");
        // A lake cut off by one side: its surface continues level, stays over
        // its bed, and closes well short of the hills.
        const float level = ground.heightAt(90, 0), radius = 24;
        auto basinMap = ground.heightmap();
        for (int z = 0; z < basinMap.resolution; ++z) for (int x = 0; x < basinMap.resolution; ++x) {
            auto p = ground.position(x, z);
            float r = std::hypot(p.x - 90, p.z), bowl = level + 1.2f * (r * r / (radius * radius) - 1);
            float& h = basinMap.heights[size_t(z) * basinMap.resolution + x];
            h = r < radius ? bowl : std::max(h, level + .1f);
        }
        TerrainSurface basin(std::move(basinMap));
        auto lake = [&](float x, float z) {
            return std::hypot(x - 90, z) < radius && basin.heightAt(x, z) < level ? std::optional(level) : std::nullopt;
        };
        auto wet = TerrainSurround::build(basin, seed, &macro, lake);
        check(basin, wet.ground);
        require(!wet.water.indices.empty() && wet.water.indices.size() % 3 == 0, "edge lake was not continued");
        float reach = 0;
        for (const auto& v : wet.water.vertices) {
            require(v.position.y == level && v.depth >= 0, "continued lake is not level over its bed");
            require(v.position.x >= 90, "continued lake enters the playable ground");
            reach = std::max(reach, v.position.x - 90);
        }
        require(reach > 1 && reach < 35, "continued lake has no nearby shore");
        for (size_t i = 0; i < wet.water.indices.size(); i += 3) {
            auto at = [&](size_t k) { return wet.water.vertices.at(wet.water.indices[i + k]).position; };
            require(glm::cross(at(1) - at(0), at(2) - at(0)).y >= 0, "continued lake faces down");
        }
        // A river runs on out of sight at both ends, level and over its bed.
        macro.river = true;
        const auto river = MacroTerrain::river(seed, macro, 180);
        if (!river) continue;
        auto fields = MacroTerrain::generate(257, 180, seed, macro);
        MacroTerrain::carve(fields, *river);
        TerrainSurface valley(fields.crop());
        auto stream = [&](float x, float z) {
            const auto place = river->at({x, z});
            return place.distance < place.half && valley.heightAt(x, z) < river->level() ? std::optional(river->level()) : std::nullopt;
        };
        auto flowing = TerrainSurround::build(valley, seed, &macro, stream);
        check(valley, flowing.ground);
        float farthest[2]{};
        for (const auto& v : flowing.water.vertices) {
            require(v.position.y == river->level() && v.depth >= 0, "continued river is not level over its bed");
            const float out = std::max(std::abs(v.position.x), std::abs(v.position.z)) - 90;
            float& end = farthest[river->at({v.position.x, v.position.z}).straight > 0];
            end = std::max(end, out);
        }
        require(farthest[0] > 80 && farthest[1] > 80, "the river stops just outside the map");
    }
}
