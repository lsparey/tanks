#include "TerrainMenuScreen.h"

#include <algorithm>
#include <iterator>

#include "HudCanvas.h"

namespace TerrainMenuScreen {
using namespace HudStyle;
namespace {
constexpr float kLeft = 232, kFull = 560;
constexpr const char* kLandforms[] = {"MIXED", "HILLS", "RIDGES", "PLAIN", "BASIN", "VALLEY"};
struct Choice { const char* title; const char* description; };
constexpr Choice kChoices[ItemCount] = {
    {"ORIGINAL TERRAIN", "ROLLING HILLS AND A WINDING RIVER. LOADS QUICKLY."},
    {"ADVANCED TERRAIN", "RAIN-WORN HILLS, ROCK FACES, RIVERS AND LAKES. SLOWER."},
    {}, {}, {},
    {}, {}, {}, {}, {}, {},
    {"FREEROAM", "DRIVE AND EXPLORE. NO OPPONENT AND NO TURNS."},
    {"1V1 MATCH", "TURN-BASED DUEL AGAINST THE COMPUTER."},
    {"TWO PLAYERS", "THE SAME DUEL, TAKING TURNS AT THIS SCREEN."},
    {"EASY", "POOR SHOT, NO COVER"},
    {"MEDIUM", "FAIR SHOT, USES COVER"},
    {"HARD", "GOOD SHOT, USES COVER"},
    {}, {},
};
}  // namespace

const std::array<Rect, ItemCount>& controls() {
    static const std::array<Rect, ItemCount> rects = {{
        {kLeft, 126, kFull, 50}, {kLeft, 182, kFull, 50},
        {kLeft, 262, 264, 38}, {504, 262, 176, 38}, {688, 262, 104, 38},
        {kLeft, 330, 88.33f, 38}, {326.33f, 330, 88.33f, 38}, {420.67f, 330, 88.33f, 38}, {515.00f, 330, 88.33f, 38}, {609.33f, 330, 88.33f, 38}, {703.67f, 330, 88.33f, 38},
        {kLeft, 432, kFull, 50}, {kLeft, 488, kFull, 50}, {kLeft, 544, kFull, 50},
        {kLeft, 630, 182, 50}, {421, 630, 182, 50}, {610, 630, 182, 50},
        {kLeft, 722, 448, 48}, {688, 722, 104, 48},
    }};
    return rects;
}

int beside(int item, int direction) {
    const int next = item + direction;
    return next >= 0 && next < ItemCount && controls()[next].y == controls()[item].y ? next : item;
}

int neighbour(int item, int direction) {
    const Rect& from = controls()[item];
    int next = item;
    do next = (next + direction + ItemCount) % ItemCount; while (controls()[next].y == from.y);
    // The whole of that row, and whichever of it lies closest across.
    const float row = controls()[next].y, centre = from.x + from.w / 2;
    auto away = [&](int i) {
        const Rect& r = controls()[i];
        return std::max({r.x - centre, centre - (r.x + r.w), 0.f});
    };
    for (int i = 0; i < ItemCount; ++i)
        if (controls()[i].y == row && away(i) < away(next)) next = i;
    return next;
}

void draw(HudGeometry& hud, glm::vec2 viewportPixels, const State& s) {
    if (viewportPixels.x <= 0 || viewportPixels.y <= 0) return;
    HudCanvas c(hud, viewportPixels, {kWidth, kHeight});
    c.text("NEW GAME", kLeft, 60, heading, white);
    c.text("TERRAIN", kLeft, 106, small, grey);
    c.text("LANDFORM", kLeft, 244, small, grey);
    c.text("SEED", 504, 244, small, grey);
    c.text("WEATHER", kLeft, 312, small, grey);
    c.text("GAME", kLeft, 412, small, grey);
    c.text("OPPONENT", kLeft, 610, small, grey);
    for (int i = 0; i < ItemCount; ++i) {
        const Rect& r = controls()[i];
        const bool disabled = (i == ItemLandform && !s.advanced) || (i == ItemStart && !s.seedValid) ||
                              (i >= ItemEasy && i <= ItemHard && s.game != ItemMatch);
        const bool chosen = i == (s.advanced ? ItemAdvanced : ItemOriginal) || i == s.game || i == ItemClear + s.weather ||
                            (s.game == ItemMatch && i == ItemEasy + s.difficulty);
        const bool lit = !disabled && (s.hovered == i || s.focus == i);
        if (i == ItemStart && !disabled) c.rect(r.x, r.y, r.w, r.h, lit ? accent : accent * .8f);
        else c.button(r.x, r.y, r.w, r.h, chosen, lit);
        if (!kChoices[i].title) continue;
        c.text(kChoices[i].title, r.x + 18, r.y + 11, body, disabled ? dim : chosen ? accent : white);
        c.text(kChoices[i].description, r.x + 18, r.y + 30, small, disabled ? dim : grey);
    }
    auto label = [&](int item, std::string_view text, glm::vec3 color) {
        const Rect& r = controls()[item];
        c.centered(text, r.x + r.w / 2, r.y + r.h / 2 - 3.5f * body, body, color);
    };
    const Rect& form = controls()[ItemLandform];
    const Rect& seed = controls()[ItemSeed];
    c.text(s.advanced ? kLandforms[s.landform] : "ADVANCED TERRAIN ONLY", form.x + 18, form.y + 14, body, s.advanced ? white : dim);
    if (s.focus == ItemSeed && s.seedSelected && !s.seed.empty())
        c.rect(seed.x + 14, seed.y + 9, textWidth(s.seed, body) + 8, 20, accent, .35f);
    c.text(s.seed.empty() ? "-" : s.seed, seed.x + 18, seed.y + 14, body, white);
    label(ItemRandom, "RANDOM", white);
    constexpr const char* kWeathers[] = {"CLEAR", "EVENING", "OVERCAST", "MIST", "RAIN", "RANDOM"};
    for (int i = 0; i < int(std::size(kWeathers)); ++i) label(ItemClear + i, kWeathers[i], i == s.weather ? accent : white);
    label(ItemStart, "START GAME", s.seedValid ? panel : dim);
    label(ItemBack, "BACK", white);
    const ButtonNames& names = buttonNames(s.device);
    if (s.seedValid && s.device != InputDevice::Keyboard)
        c.text(std::string(names.move) + "  MOVE      " + names.select + "  SELECT      " + names.back + "  BACK", kLeft, 794, small, grey);
    else if (s.seedValid) c.text("TAB OR ARROWS  MOVE      ENTER  SELECT      ESC  BACK", kLeft, 794, small, grey);
    else c.text("ENTER A SEED FROM 0 TO 4294967295", kLeft, 794, small, warn);
}

void drawJoin(HudGeometry& hud, glm::vec2 viewportPixels, const Join& s) {
    if (viewportPixels.x <= 0 || viewportPixels.y <= 0) return;
    HudCanvas c(hud, viewportPixels, {kWidth, kHeight});
    c.text("TWO PLAYERS", kLeft, 240, heading, white);
    c.text("PRESS A OR CROSS ON YOUR OWN CONTROLLER", kLeft, 280, small, grey);
    for (int i = 0; i < 2; ++i) {
        const float y = 308 + 72.f * i;
        const auto& device = s.joined[static_cast<size_t>(i)];
        const bool next = !device && (i == 0 || s.joined[0]);
        c.button(kLeft, y, kFull, 64, device.has_value(), next);
        c.text(i == 0 ? "PLAYER 1" : "PLAYER 2", kLeft + 18, y + 16, body, device ? accent : next ? white : dim);
        c.text(!device ? "PRESS TO JOIN" : *device == InputDevice::PlayStation ? "PLAYSTATION CONTROLLER" : "XBOX CONTROLLER",
               kLeft + 18, y + 38, small, device || next ? grey : dim);
        if (device) c.right("READY", kLeft + kFull - 18, y + 26, body, accent);
    }
    const bool keys = s.device == InputDevice::Keyboard;
    const char* share = keys ? "ENTER" : s.device == InputDevice::PlayStation ? "SQUARE" : "X";
    c.text(std::string(share) + "  SHARE THE CONTROLS INSTEAD      " + (keys ? "ESC" : buttonNames(s.device).back) + "  BACK", kLeft, 470, small, grey);
}
}
