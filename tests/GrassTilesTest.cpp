#include "scene/GrassTiles.h"

#include <cstdlib>
#include <iostream>

namespace {
void check(bool ok, const char* what) {
    if (!ok) {
        std::cerr << "FAILED: " << what << '\n';
        std::exit(1);
    }
}
}  // namespace

int main() {
    const float worldSize = 180.0f;
    GrassTiles tiles(worldSize, [](float x, float) { return x * 0.1f; });
    // Planes that accept everything, then one that keeps only x > 0.
    std::array<glm::vec4, 6> open;
    open.fill({0.0f, 0.0f, 0.0f, 1.0f});
    auto right = open;
    right[0] = {1.0f, 0.0f, 0.0f, 0.0f};

    glm::vec3 eye(3.3f, 4.0f, -7.1f);
    auto all = tiles.visible(eye, open);
    check(!all.empty(), "grass is drawn around the camera");
    float previous = 0.0f;
    size_t blades = 0;
    for (const auto& tile : all) {
        glm::vec2 at(eye.x, eye.z);
        float nearest = glm::length(glm::clamp(at, tile.corner, tile.corner + GrassTiles::kTileSize) - at);
        check(nearest < GrassTiles::kRange, "no tile is out of range");
        check(nearest >= previous - 1e-4f, "tiles run from near to far");
        previous = nearest;
        check(tile.blades > 0 && tile.blades <= GrassTiles::kBladesPerTile, "blade count fits the index buffer");
        check(tile.simple == (nearest > GrassTiles::kSimpleDistance), "far blades are simple");
        // Every blade standing at the tile's nearest point must be drawn.
        check(tile.blades >= GrassTiles::density(nearest) * GrassTiles::kBladesPerTile - 1.0f, "no blade is missed");
        blades += tile.blades;
    }
    // The view covers about a fifth of the circle.
    check(blades < 600000, "the whole circle stays affordable");
    check(all.front().blades == GrassTiles::kBladesPerTile, "grass is fullest at the camera");

    for (const auto& tile : tiles.visible(eye, right))
        check(tile.corner.x > -2.0f * GrassTiles::kTileSize, "tiles outside the view are skipped");

    // At the edge of the map, tiles stop with the terrain.
    for (const auto& tile : tiles.visible({89.0f, 4.0f, 89.0f}, open))
        check(tile.corner.x < worldSize * 0.5f && tile.corner.y < worldSize * 0.5f, "no grass past the terrain");
    check(tiles.visible({400.0f, 4.0f, 0.0f}, open).empty(), "nothing is drawn far outside the terrain");

    check(GrassTiles::density(0.0f) == 1.0f && GrassTiles::density(GrassTiles::kRange) == 0.0f, "density spans 1 to 0");
    for (float d = 0.0f; d < GrassTiles::kRange; d += 0.5f)
        check(GrassTiles::density(d + 0.5f) <= GrassTiles::density(d), "density only falls with distance");
    std::cout << "grass tiles ok, " << blades << " blades in the whole circle\n";
}
