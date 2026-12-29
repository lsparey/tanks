#include "PauseMenu.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <string>

#include "HudCanvas.h"
#include "../scene/CrateTextureGenerator.h"
#include "../scene/PowerUp.h"

namespace PauseMenu {
using namespace HudStyle;
namespace {

// Capitals only: the lettering has no small letters (see HudGeometry).
constexpr ControlLine kControls[] = {
    {"W/S", "DRIVE / REVERSE", false},
    {"A/D", "STEER", false},
    {"Q/E", "TRAVERSE TURRET", false},
    {"R/F", "GUN UP / DOWN", false},
    {"T/G", "SHOT POWER UP / DOWN", false},
    {"LMB/SPACE", "FIRE", false},
    {"V", "ARM HELD POWER-UP", false},
    {"C", "CYCLE CAMERA", false},
    {"ARROWS", "MOVE FREE CAMERA", true},
    {"SPACE/CTRL", "FREE CAMERA UP / DOWN", true},
    {"MOUSE", "LOOK IN FREE CAMERA", true},
    {"H", "SHOW OR HIDE CONTROLS", false},
    {"ALT+ENTER", "FULL SCREEN OR WINDOW", false},
    {"F3", "FRAME RATE AND DIAGNOSTICS", false},
    {"F12", "SCREENSHOT", false},
    {"N", "RESTART MATCH WHEN OVER", false},
    {"ESC", "PAUSE MENU", false},
};

constexpr ControlLine kXboxControls[] = {
    {"LEFT STICK", "DRIVE AND STEER", false},
    {"RIGHT STICK", "TURRET AND GUN", false},
    {"LB/RB", "SHOT POWER DOWN / UP", false},
    {"LT", "HOLD TO AIM DOWN THE GUN", false},
    {"RT", "FIRE", false},
    {"X", "ARM HELD POWER-UP", false},
    {"Y", "CYCLE CAMERA", false},
    {"STICKS", "MOVE AND LOOK IN FREE CAMERA", true},
    {"LB/RB", "FREE CAMERA DOWN / UP", true},
    {"VIEW", "SHOW OR HIDE CONTROLS", false},
    {"A", "RESTART MATCH WHEN OVER", false},
    {"MENU", "PAUSE MENU", false},
};
constexpr ControlLine kPlayStationControls[] = {
    {"LEFT STICK", "DRIVE AND STEER", false},
    {"RIGHT STICK", "TURRET AND GUN", false},
    {"L1/R1", "SHOT POWER DOWN / UP", false},
    {"L2", "HOLD TO AIM DOWN THE GUN", false},
    {"R2", "FIRE", false},
    {"SQUARE", "ARM HELD POWER-UP", false},
    {"TRIANGLE", "CYCLE CAMERA", false},
    {"STICKS", "MOVE AND LOOK IN FREE CAMERA", true},
    {"L1/R1", "FREE CAMERA DOWN / UP", true},
    {"SHARE", "SHOW OR HIDE CONTROLS", false},
    {"CROSS", "RESTART MATCH WHEN OVER", false},
    {"OPTIONS", "PAUSE MENU", false},
};

struct RootOption { const char* title; const char* description; };
constexpr RootOption kRootOptions[] = {
    {"CONTROLS", "WHAT EACH KEY OR BUTTON DOES"},
    {"GRAPHICS", "SHADOWS, DETAIL, REFLECTIONS AND SOUND"},
    {"HELP", "HOW TO PLAY AND WHAT THE CRATES HOLD"},
    {"QUIT", "EXIT TO DESKTOP"},
};

const char* graphicsLabel(GraphicsRow row) {
    switch (row) {
        case GraphicsRow::Display: return "DISPLAY";
        case GraphicsRow::Resolution: return "RENDER RESOLUTION";
        case GraphicsRow::Shadows: return "SHADOWS";
        case GraphicsRow::TreeShadows: return "TREE SHADOWS";
        case GraphicsRow::RayQuality: return "RAY QUALITY";
        case GraphicsRow::AmbientOcclusion: return "AMBIENT OCCLUSION";
        case GraphicsRow::TreeDetail: return "TREE DETAIL";
        case GraphicsRow::Reflections: return "REFLECTIONS";
        case GraphicsRow::AntiAliasing: return "ANTI-ALIASING";
        case GraphicsRow::Glow: return "GLOW";
        case GraphicsRow::Sound: return "SOUND";
        case GraphicsRow::Count: break;
    }
    return "";
}
const char* graphicsKey(GraphicsRow row) {
    switch (row) {
        case GraphicsRow::Display: return "ALT+ENTER";
        case GraphicsRow::Resolution: return "";
        case GraphicsRow::Shadows: return "F5";
        case GraphicsRow::TreeShadows: return "F6";
        case GraphicsRow::RayQuality: return "";
        case GraphicsRow::AmbientOcclusion: return "F7";
        case GraphicsRow::TreeDetail: return "F8";
        case GraphicsRow::Reflections: return "F9";
        case GraphicsRow::AntiAliasing: return "F11";
        case GraphicsRow::Glow: return "";
        case GraphicsRow::Sound: return "";
        case GraphicsRow::Count: break;
    }
    return "";
}
std::string graphicsValue(GraphicsRow row, const Graphics& g) {
    auto onOff = [](bool v) { return std::string(v ? "ON" : "OFF"); };
    switch (row) {
        case GraphicsRow::Display: return g.fullScreen ? "FULL SCREEN" : "WINDOW";
        case GraphicsRow::Resolution: return std::to_string(int(std::lround(g.renderScale * 100))) + "%";
        case GraphicsRow::Shadows: return onOff(g.shadows);
        case GraphicsRow::TreeShadows:
            return g.treeShadowMode == 0 ? "RAY TRACED" : "SHADOW MAPS";
        case GraphicsRow::RayQuality: return g.rayQuality >= 2 ? "HIGH" : g.rayQuality == 1 ? "MEDIUM" : "LOW";
        case GraphicsRow::AmbientOcclusion: return onOff(g.ambientOcclusion);
        case GraphicsRow::TreeDetail: return g.fullTreeDetail ? "FULL" : "REDUCED";
        case GraphicsRow::Reflections: return onOff(g.reflections);
        case GraphicsRow::AntiAliasing: return g.antiAliasing ? "TAA ON" : "OFF";
        case GraphicsRow::Glow: return onOff(g.glow);
        case GraphicsRow::Sound: return onOff(g.sound);
        case GraphicsRow::Count: break;
    }
    return "";
}

struct CrateHelp { PowerUpType type; const char* name; const char* effect; bool armed = false; };
constexpr CrateHelp kCrates[] = {
    {PowerUpType::ExtraShell, "EXTRA SHELL", "ONE MORE SHOT THIS TURN. APPLIES ON PICKUP."},
    {PowerUpType::IncreasedDamage, "MORE DAMAGE", "NEXT SHOT DEALS DOUBLE DAMAGE.", true},
    {PowerUpType::LargerSplash, "BIGGER BLAST", "NEXT SHOT HAS A 1.5X BLAST RADIUS.", true},
    {PowerUpType::AimAssist, "AIM ASSIST", "SHOWS THE PREDICTED SHOT PATH WHILE ARMED.", true},
    {PowerUpType::TighterAccuracy, "TIGHTER ACCURACY", "PERMANENTLY REDUCES SHOT SCATTER."},
    {PowerUpType::MoreFuel, "MORE FUEL", "10 FUEL NOW AND 10 MORE TANK CAPACITY. PERMANENT."},
};
constexpr const char* kHowToPlay[] = {
    "TURN-BASED DUEL AGAINST ONE OPPONENT TANK.",
    "ON YOUR TURN, DRIVE (EVERY METRE AND PIVOT BURNS FUEL), THEN AIM THE GUN.",
    "RANGE COMES FROM SHOT POWER. FIRE WHENEVER YOU ARE READY.",
    "YOUR TURN ENDS WHEN YOU HAVE NO SHELLS LEFT. FUEL AND SHELLS REFILL.",
    "THREE FULL HITS DESTROY A TANK. HITS ON THE FRONT ARMOUR DO HALF DAMAGE.",
    "THE MAP SHOWS THE OPPONENT IN RED WHILE YOUR TANK CAN SEE IT,",
    "THEN AN OUTLINE WHERE IT WAS LAST SEEN.",
    "DRIVE OVER A CRATE TO COLLECT THE POWER-UP ITS STENCIL SHOWS:",
};

// Panel geometry shared by layout() and draw() so hit rectangles and pixels
// can never disagree.
constexpr float kPanelW = 620, kPad = 24, kTitleH = 60, kFooterH = 32;
constexpr float kButtonH = 48, kButtonGap = 10, kRowH = 30, kRowGap = 4, kLineH = 18;
// Help is the tallest page; these and the panel sitting a little above the middle
// keep it clear of the readings along the bottom of the minimum 700-high canvas.
constexpr float kIconBox = 30, kCrateRowH = 36;

struct Frame {
    Rect panel;
    float contentY;  // first content row's top
    std::vector<Button> buttons;
};

size_t visibleControlCount(const State& s) {
    size_t n = 0;
    for (const auto& line : controlLines(s.device)) if (!(s.matchActive && line.freeCameraOnly)) ++n;
    return n;
}

Frame frame(glm::vec2 canvas, const State& s) {
    Frame f;
    float contentH = 0;
    switch (s.page) {
        case Page::Root: contentH = std::size(kRootOptions) * (kButtonH + kButtonGap) - kButtonGap; break;
        case Page::Controls: contentH = visibleControlCount(s) * kLineH + kButtonGap + kButtonH; break;
        case Page::Graphics: contentH = size_t(GraphicsRow::Count) * (kRowH + kRowGap) - kRowGap + kButtonGap + kButtonH; break;
        case Page::Help: contentH = std::size(kHowToPlay) * kLineH + 10 + std::size(kCrates) * kCrateRowH + kButtonGap + kButtonH; break;
    }
    float panelH = kTitleH + contentH + kPad + kFooterH;
    f.panel = {canvas.x / 2 - kPanelW / 2, (canvas.y - panelH) * .4f, kPanelW, panelH};
    f.contentY = f.panel.y + kTitleH;
    float bx = f.panel.x + kPad, bw = kPanelW - kPad * 2;
    auto back = [&](float y) { f.buttons.push_back({{bx, y, bw, kButtonH}, ItemBack}); };
    switch (s.page) {
        case Page::Root:
            for (size_t i = 0; i < std::size(kRootOptions); ++i)
                f.buttons.push_back({{bx, f.contentY + i * (kButtonH + kButtonGap), bw, kButtonH}, ItemControls + int(i)});
            break;
        case Page::Controls:
            back(f.contentY + visibleControlCount(s) * kLineH + kButtonGap);
            break;
        case Page::Graphics:
            for (int i = 0; i < int(GraphicsRow::Count); ++i)
                f.buttons.push_back({{bx, f.contentY + i * (kRowH + kRowGap), bw, kRowH}, ItemGraphicsRow + i});
            back(f.contentY + int(GraphicsRow::Count) * (kRowH + kRowGap) - kRowGap + kButtonGap);
            break;
        case Page::Help:
            back(f.contentY + std::size(kHowToPlay) * kLineH + 10 + std::size(kCrates) * kCrateRowH + kButtonGap);
            break;
    }
    return f;
}

const char* pageTitle(Page page) {
    switch (page) {
        case Page::Root: return "PAUSED";
        case Page::Controls: return "CONTROLS";
        case Page::Graphics: return "GRAPHICS";
        case Page::Help: return "HELP";
    }
    return "";
}

// The crate stencil, rasterised from the same signed-distance glyph the
// crate texture is stamped with -- a grid of tiny quads with coverage-based
// alpha, since the HUD pipeline draws flat colour only, no textures.
void crateIcon(HudCanvas& c, float x, float y, float box, PowerUpType type) {
    constexpr int kCells = 18;
    const float cell = box / kCells, radius = box * .42f;
    glm::vec3 paint = CrateTextureGenerator::iconPaint(type);
    c.rect(x, y, box, box, glm::vec3(.42f, .31f, .18f));  // wood-toned backing
    for (int j = 0; j < kCells; ++j) {
        for (int i = 0; i < kCells; ++i) {
            glm::vec2 centre(x + (i + .5f) * cell, y + (j + .5f) * cell);
            glm::vec2 p = (centre - glm::vec2(x + box / 2, y + box / 2)) / radius;
            float distancePx = CrateTextureGenerator::iconDistance(type, p) * radius;
            float coverage = glm::clamp(.5f - distancePx / cell, 0.f, 1.f);
            if (coverage > .02f) c.rect(x + i * cell, y + j * cell, cell, cell, paint, coverage);
        }
    }
}

}  // namespace

std::span<const ControlLine> controlLines(InputDevice device) {
    switch (device) {
        case InputDevice::Keyboard: break;
        case InputDevice::Xbox: return kXboxControls;
        case InputDevice::PlayStation: return kPlayStationControls;
    }
    return kControls;
}

std::vector<Button> layout(glm::vec2 viewportPixels, const State& s) {
    if (viewportPixels.x <= 0 || viewportPixels.y <= 0) return {};
    return frame(viewportPixels / canvasScale(viewportPixels), s).buttons;
}

void draw(HudGeometry& hud, glm::vec2 viewportPixels, const State& s) {
    if (viewportPixels.x <= 0 || viewportPixels.y <= 0) return;
    HudCanvas c(hud, viewportPixels);
    const ButtonNames& names = buttonNames(s.device);
    Frame f = frame(c.size, s);
    c.rect(0, 0, c.size.x, c.size.y, panel, .55f);
    c.rect(f.panel.x, f.panel.y, f.panel.w, f.panel.h, panel, .95f);
    c.text(pageTitle(s.page), f.panel.x + kPad, f.panel.y + 22, heading, white);
    for (size_t i = 0; i < f.buttons.size(); ++i) {
        const Rect& r = f.buttons[i].rect;
        c.button(r.x, r.y, r.w, r.h, int(i) == s.focus, int(i) == s.hovered);
    }

    float x = f.panel.x + kPad, y = f.contentY;
    switch (s.page) {
        case Page::Root:
            for (size_t i = 0; i < std::size(kRootOptions); ++i) {
                const Rect& r = f.buttons[i].rect;
                bool active = int(i) == s.focus;
                c.text(kRootOptions[i].title, r.x + 18, r.y + 10, body, active ? accent : white);
                c.text(kRootOptions[i].description, r.x + 18, r.y + 29, small, grey);
            }
            break;
        case Page::Controls:
            for (const auto& line : controlLines(s.device)) {
                if (s.matchActive && line.freeCameraOnly) continue;
                c.text(line.key, x, y + 3, small, accent);
                c.text(line.action, x + 110, y + 3, small, white);
                y += kLineH;
            }
            break;
        case Page::Graphics:
            for (int i = 0; i < int(GraphicsRow::Count); ++i) {
                auto row = GraphicsRow(i);
                const Rect& r = f.buttons[i].rect;
                c.text(graphicsLabel(row), r.x + 18, r.y + 9, body, white);
                std::string value = graphicsValue(row, s.graphics);
                bool on = value != "OFF" && value != "REDUCED";
                c.right(value, r.x + r.w - 18, r.y + 9, body, on ? white : grey);
                c.text(graphicsKey(row), r.x + r.w - 190, r.y + 11, small, grey);
            }
            break;
        case Page::Help:
            for (const char* line : kHowToPlay) { c.text(line, x, y + 3, small, white); y += kLineH; }
            y += 10;
            for (const auto& crate : kCrates) {
                crateIcon(c, x, y + (kCrateRowH - kIconBox) / 2, kIconBox, crate.type);
                c.text(crate.name, x + kIconBox + 14, y + 5, body, white);
                const std::string effect = crate.armed ? std::string(crate.effect) + " ARM WITH " + names.arm + "." : crate.effect;
                c.text(effect, x + kIconBox + 14, y + 22, small, grey);
                y += kCrateRowH;
            }
            break;
    }
    const Rect& back = f.buttons.back().rect;
    if (s.page != Page::Root) c.centered("BACK", back.x + back.w / 2, back.y + 18, body, white);
    const std::string hint = std::string(names.back) + (s.page == Page::Root ? "  RESUME      " : "  BACK      ") +
                             names.move + "  MOVE      " + names.select + "  SELECT";
    c.text(hint, f.panel.x + kPad, f.panel.y + f.panel.h - kFooterH + 8, small, grey);
}
}
