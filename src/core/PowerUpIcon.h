#pragma once

#include "HudCanvas.h"
#include "../scene/PowerUp.h"

// A power-up as the display shows it: the stencil its crate carries, and its name.
namespace PowerUpIcon {
const char* name(PowerUpType type);
const char* brief(PowerUpType type);  // what it does, in a few words
// The bare stencil, `radius` logical pixels from its middle to its edge.
void draw(HudCanvas& c, glm::vec2 centre, float radius, PowerUpType type, float alpha = 1);
}
