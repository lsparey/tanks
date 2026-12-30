#include "PowerUpIcon.h"

#include "../scene/CrateTextureGenerator.h"

#include <algorithm>
#include <cmath>

namespace PowerUpIcon {
const char* name(PowerUpType type) {
    switch (type) {
        case PowerUpType::ExtraShell: return "EXTRA SHELL";
        case PowerUpType::IncreasedDamage: return "MORE DAMAGE";
        case PowerUpType::LargerSplash: return "BIGGER BLAST";
        case PowerUpType::Mortar: return "MORTAR";
        case PowerUpType::TighterAccuracy: return "TIGHTER ACCURACY";
        case PowerUpType::MoreFuel: return "MORE FUEL";
    }
    return "";
}

const char* brief(PowerUpType type) {
    switch (type) {
        case PowerUpType::ExtraShell: return "ONE SHOT THAT DOES NOT END YOUR TURN";
        case PowerUpType::IncreasedDamage: return "ONE SHOT WITH DOUBLE THE DAMAGE";
        case PowerUpType::LargerSplash: return "ONE SHOT WITH A WIDER BLAST";
        case PowerUpType::Mortar: return "FIRE FROM ABOVE FOR ONE TURN";
        case PowerUpType::TighterAccuracy: return "LESS SCATTER FROM NOW ON";
        case PowerUpType::MoreFuel: return "20 FUEL NOW, AND A BIGGER TANK";
    }
    return "";
}

// The display draws flat colour only, so the shape is built from cells a pixel or two
// across, softened at its edge. Solid stretches of a row are one quad.
void draw(HudCanvas& c, glm::vec2 centre, float radius, PowerUpType type, float alpha) {
    const float extent = radius * 1.15f, pixels = 2 * extent * c.scale;
    if (pixels < 2) return;
    const float cell = std::max(1.f, std::round(pixels / 48)) / c.scale;
    const int count = int(std::ceil(2 * extent / cell));
    // On whole pixels, so neighbouring cells neither overlap nor leave a gap.
    const glm::vec2 corner = (glm::round(c.origin + (centre - extent) * c.scale) - c.origin) / c.scale;
    const glm::vec3 paint = CrateTextureGenerator::iconPaint(type);
    for (int j = 0; j < count; ++j) {
        int solid = 0;
        for (int i = 0; i <= count; ++i) {
            const glm::vec2 at = corner + (glm::vec2(i, j) + .5f) * cell;
            const float coverage = i == count ? 0 :
                glm::clamp(.5f - CrateTextureGenerator::iconDistance(type, (at - centre) / radius) * radius / cell, 0.f, 1.f);
            if (coverage >= 1) { ++solid; continue; }
            if (solid) c.rect(corner.x + (i - solid) * cell, corner.y + j * cell, solid * cell, cell, paint, alpha);
            solid = 0;
            if (coverage > .02f) c.rect(corner.x + i * cell, corner.y + j * cell, cell, cell, paint, coverage * alpha);
        }
    }
}
}
