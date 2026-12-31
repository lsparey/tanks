#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <glm/glm.hpp>

#include "Credits.h"
#include "InputDevice.h"
#include "../render/HudGeometry.h"

// The main menu and the in-game pause menu (Escape), which share their pages, drawn through the same HudGeometry/HudCanvas
// path as the combat HUD so it can be laid out and previewed headlessly
// (tools/HudPreview.cpp) and structurally tested. Like CombatHud this is a
// dumb renderer of a State struct: Application owns the state, feeds input
// through layout()'s hit rectangles and applies the results (toggling
// renderer options, quitting) itself.
namespace PauseMenu {
enum class Page { Root, Options, Controls, Graphics, Sound, Help, Credits, Dlss };

// One row of the Graphics page; the order here is the order drawn.
enum class GraphicsRow { Display, Dlss, Fsr, Resolution, Shadows, TreeShadows, BouncedLight, RayQuality, AmbientOcclusion, TreeDetail, Reflections, AntiAliasing, Glow, Count };
enum class SoundRow { On, Master, Engine, Effects, Vibration, Count };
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
    int fsr = 0;             // Fsr::Mode, likewise. Only one of the two is on at a time
    uint32_t fsrModes = 0;
    bool glow = true;
    bool sound = true;
    int masterVolume = 100, engineVolume = 50, effectsVolume = 100;  // percent, in steps of kVolumeStep
    int vibration = 100;  // of a controller, likewise
};

inline constexpr int kVolumeStep = 10;
// Which setting a row of the Sound page is; none for the switch.
int Graphics::*volumeOf(SoundRow row);

// In the menu's order, which is Dlss::Mode's.
const char* dlssName(int mode);
const char* fsrName(int mode);  // and Fsr::Mode's

// Item ids reported by layout(). Graphics rows are ItemGraphicsRow +
// int(GraphicsRow), and Sound rows likewise.
enum Item : int { ItemOptions, ItemControls, ItemGraphics, ItemSound, ItemHelp, ItemCredits, ItemNewGame, ItemMainMenu, ItemQuit, ItemBack, ItemLicences,
                   ItemDlssText, ItemDlssAccept, ItemDlssFile, ItemDlssStop, ItemDlssAgain, ItemGraphicsRow, ItemSoundRow = ItemGraphicsRow + int(GraphicsRow::Count) };

// NVIDIA DLSS where the card could use it but NVIDIA's files are not there yet. Its row then leads
// to a page that shows their licence and fetches the files once it is accepted.
struct DlssOffer {
    enum class Stage { None, Offered, FetchingLicence, Licence, Fetching, Done, Failed, Unavailable };
    Stage stage = Stage::None;
    int percent = 0;
    std::string why;                 // it did not work
    bool endedBadly = false;         // the game ended while it was starting last time
    std::vector<std::string> lines;  // the licence, from wrapped()
    int sheet = 0;                   // which part of it is shown
};
// A long text in lines that fit the page, in letters the lettering has.
std::vector<std::string> wrapped(std::string_view text);
int sheets(const DlssOffer& offer);

struct State {
    Page page = Page::Root;
    bool mainMenu = false;  // before a game, rather than during one
    int focus = 0;     // index into layout()'s buttons (keyboard)
    int hovered = -1;  // likewise, for the mouse; -1 when over nothing
    bool matchActive = false;  // hides free-camera controls, same as the H overlay
    Graphics graphics;
    InputDevice device = InputDevice::Keyboard;  // whose buttons are named
    Credits::About about;
    DlssOffer dlss;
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

// Where BACK goes from a page, and the item there that led to it.
struct Parent { Page page; int item; };
Parent parentOf(Page page);

// The current page's buttons in logical pixels (HudStyle::canvasScale) in
// keyboard-focus order; empty on pages with nothing to activate.
std::vector<Button> layout(glm::vec2 viewportPixels, const State& state);
// The volume a click at x sets on a Sound page row's bar, in the same logical pixels.
int volumeAt(const Rect& row, float x);
void draw(HudGeometry& hud, glm::vec2 viewportPixels, const State& state);
}
