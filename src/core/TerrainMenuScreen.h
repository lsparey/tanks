#pragma once

#include <array>
#include <string>

#include <glm/glm.hpp>

#include "../render/HudGeometry.h"

// What the start menu shows, apart from the window and input handling in
// Application::selectTerrain, so that it can be previewed and tested without Vulkan.
namespace TerrainMenuScreen {
inline constexpr float kWidth = 1024, kHeight = 810;
struct Rect {
    float x, y, w, h;
    bool contains(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};
// Controls in keyboard-focus order.
enum Item {
    ItemOriginal, ItemAdvanced, ItemLandform, ItemSeed, ItemRandom, ItemFreeroam, ItemMatch,
    ItemEasy, ItemMedium, ItemHard, ItemStart, ItemQuit, ItemCount
};
const std::array<Rect, ItemCount>& controls();

struct State {
    bool advanced = false, match = true;
    int landform = 0, difficulty = 1;  // indices into Application's own lists
    std::string seed;
    bool seedSelected = false, seedValid = true;
    int focus = ItemStart, hovered = -1;
};
void draw(HudGeometry& hud, glm::vec2 viewportPixels, const State& state);
}
