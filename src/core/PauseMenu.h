#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include <glm/glm.hpp>

#include "Credits.h"
#include "InputDevice.h"
#include "../render/HudGeometry.h"

// In-game pause menu (Escape), drawn through the same HudGeometry/HudCanvas
// path as the combat HUD so it can be laid out and previewed headlessly
// (tools/HudPreview.cpp) and structurally tested. Like CombatHud this is a
// dumb renderer of a State struct: Application owns the state, feeds input
// through layout()'s hit rectangles and applies the results (toggling
// renderer options, quitting) itself.
namespace PauseMenu {
enum class Page { Root, Controls, Graphics, Help, Credits };

// One row of the Graphics page; the order here is the order drawn.
enum class GraphicsRow { Display, Dlss, Resolution, Shadows, TreeShadows, BouncedLight, RayQuality, AmbientOcclusion, TreeDetail, Reflections, AntiAliasing, Glow, Sound, Count };
struct Graphics {
    bool fullScreen = false;
    bool shadows = true;
    int treeShadowMode = 1;  // 0 ray traced, 1 shadow maps (see Application::setTreeShadowMode)
    int bouncedLight = 0;    // 0 off, 1 on, 2 full (see Application::setBouncedLight)
    int rayQuality = 1;      // 0 low, 1 medium, 2 high (see Application::setRayQuality)
    float renderScale = 0.85f;  // internal 3D resolution fraction (see Application::setRenderScale)
    bool ambientOcclusion = true;
    bool fullTreeDetail = false;
    bool reflections = true;
    bool antiAliasing = true;
    int dlss = 0;            // Dlss::Mode; stands in for renderScale and antiAliasing
    uint32_t dlssModes = 0;  // bit n: mode n can be used here. Not a choice, and not saved
    bool glow = true;
    bool sound = true;
};

// In the menu's order, which is Dlss::Mode's.
const char* dlssName(int mode);

// Item ids reported by layout(). Graphics rows are ItemGraphicsRow +
// int(GraphicsRow).
enum Item : int { ItemControls, ItemGraphics, ItemHelp, ItemCredits, ItemNewGame, ItemQuit, ItemBack, ItemLicences, ItemGraphicsRow };

struct State {
    Page page = Page::Root;
    int focus = 0;     // index into layout()'s buttons (keyboard)
    int hovered = -1;  // likewise, for the mouse; -1 when over nothing
    bool matchActive = false;  // hides free-camera controls, same as the H overlay
    Graphics graphics;
    InputDevice device = InputDevice::Keyboard;  // whose buttons are named
    Credits::About about;
};

struct Rect {
    float x, y, w, h;
    bool contains(glm::vec2 p) const { return p.x >= x && p.x < x + w && p.y >= y && p.y < y + h; }
};
struct Button { Rect rect; int item; };

// Bindings shown on the Controls page and the in-HUD H overlay -- one table
// for each device, shared so the two can't drift apart. freeCameraOnly lines are dropped
// under --match, where the free camera is unreachable.
struct ControlLine { const char* key; const char* action; bool freeCameraOnly; };
std::span<const ControlLine> controlLines(InputDevice device);

// The current page's buttons in logical pixels (HudStyle::canvasScale) in
// keyboard-focus order; empty on pages with nothing to activate.
std::vector<Button> layout(glm::vec2 viewportPixels, const State& state);
void draw(HudGeometry& hud, glm::vec2 viewportPixels, const State& state);
}
