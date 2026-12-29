#pragma once

#include "PowerUp.h"
#include "../render/Vertex.h"

#include <cstdint>
#include <vector>

// A power-up's crate icon as a solid, glowing object: upright, facing +Z, within about
// one unit of its centre.
namespace PowerUpShape {
inline constexpr float kHalfDepth = 0.30f;
void append(PowerUpType type, std::vector<Vertex>& vertices, std::vector<uint32_t>& indices);
// Its paint as light, brightest channel 1.
glm::vec3 glow(PowerUpType type);
}
