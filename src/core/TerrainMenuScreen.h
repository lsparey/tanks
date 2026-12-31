#pragma once

#include <array>
#include <optional>
#include <string>

#include <glm/glm.hpp>

#include "InputDevice.h"
#include "../render/HudGeometry.h"

// What the start menu shows, apart from the window and input handling in
// Application::selectTerrain, so that it can be previewed and tested without Vulkan.
namespace TerrainMenuScreen {
inline constexpr float kWidth = 1024, kHeight = 876;
struct Rect {
    float x, y, w, h;
    bool contains(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};
// Controls in keyboard-focus order.
enum Item {
    ItemOriginal, ItemAdvanced, ItemLandform, ItemSeed, ItemRandom,
    ItemClear, ItemEvening, ItemOvercast, ItemMist, ItemRain, ItemAnyWeather, ItemFreeroam, ItemMatch, ItemTwoPlayer,
    ItemEasy, ItemMedium, ItemHard, ItemStart, ItemBack, ItemCount
};
const std::array<Rect, ItemCount>& controls();
// Where a controller's d-pad goes from an item: to the nearest one in the row
// below (1) or above (-1), wrapping round, or to the one beside it in its own
// row, right (1) or left (-1). Keyboards step through every item instead.
int neighbour(int item, int direction);
int beside(int item, int direction);

struct State {
    bool advanced = false;
    int game = ItemMatch;  // or ItemFreeroam or ItemTwoPlayer
    int landform = 0, difficulty = 1;  // indices into Application's own lists
    std::string seed;
    bool seedSelected = false, seedValid = true;
    int focus = ItemStart, hovered = -1;
    InputDevice device = InputDevice::Keyboard;
    int weather = 0;  // a Weather::Kind, or Weather::Count for a random one
};
void draw(HudGeometry& hud, glm::vec2 viewportPixels, const State& state);

// Two players saying which controller is whose.
struct Join {
    std::array<std::optional<InputDevice>, 2> joined;
    InputDevice device = InputDevice::Keyboard;
};
void drawJoin(HudGeometry& hud, glm::vec2 viewportPixels, const Join& state);
}
