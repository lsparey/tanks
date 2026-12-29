#include "PowerUpShape.h"

#include "CrateTextureGenerator.h"
#include "../render/VoxelSurface.h"

#include <algorithm>
#include <cmath>

namespace PowerUpShape {
glm::vec3 glow(PowerUpType type) {
    const glm::vec3 light = glm::pow(CrateTextureGenerator::iconPaint(type), glm::vec3(2.2f));
    return light / std::max({light.r, light.g, light.b});
}

void append(PowerUpType type, std::vector<Vertex>& vertices, std::vector<uint32_t>& indices) {
    constexpr float kCell = 1.0f / 24.0f, kBevel = 0.09f;
    const int reach = int(1.2f / kCell), deep = int(kHalfDepth / kCell);
    VoxelSurface::Cells cells;
    for (int y = -reach; y < reach; ++y)
        for (int x = -reach; x < reach; ++x) {
            const glm::vec2 at = (glm::vec2(x, y) + 0.5f) * kCell;
            // The icon's y points down. Its front and back edges are cut away.
            const float inside = -CrateTextureGenerator::iconDistance(type, {at.x, -at.y});
            if (inside < 0) continue;
            for (int z = -deep; z < deep; ++z)
                if (std::abs(z + 0.5f) * kCell <= kHalfDepth - std::max(0.0f, kBevel - inside)) cells.insert({x, y, z});
        }
    VoxelSurface::appendMesh(vertices, indices, cells, kCell, glow(type), 1.0f);
}
}
