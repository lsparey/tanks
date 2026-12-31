#include "PauseMenu.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <iterator>
#include <string>

#include "HudCanvas.h"
#include "PowerUpIcon.h"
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
    {"MOUSE", "MOVE THE MORTAR'S AIM", false},
    {"LMB/SPACE", "FIRE", false},
    {"1", "AIM THE MORTAR, OR BACK TO THE GUN", false},
    {"2 / 3 / 4", "MORE DAMAGE / BIGGER BLAST / EXTRA SHELL", false},
    {"HOLD G", "END TURN, OR HOLD GROUND", false},
    {"C", "CYCLE CAMERA", false},
    {"ARROWS", "MOVE FREE CAMERA", true},
    {"SPACE/CTRL", "FREE CAMERA UP / DOWN", true},
    {"MOUSE", "LOOK IN FREE CAMERA", true},
    {"H", "SHOW OR HIDE CONTROLS", false},
    {"ALT+ENTER", "FULL SCREEN OR WINDOW", false},
    {"F3", "FRAME RATE AND DIAGNOSTICS", false},
    {"F12", "SCREENSHOT", false},
    {"N", "PLAY AGAIN WHEN OVER", false},
    {"M", "CHANGE LEVEL WHEN OVER", false},
    {"ESC", "PAUSE MENU", false},
};

constexpr ControlLine kXboxControls[] = {
    {"LEFT STICK", "DRIVE AND STEER", false},
    {"RIGHT STICK", "TURRET AND GUN, OR MORTAR AIM", false},
    {"LT", "HOLD TO AIM DOWN THE GUN", false},
    {"RT", "FIRE", false},
    {"PAD LEFT", "AIM THE MORTAR, OR BACK TO THE GUN", false},
    {"PAD UP", "USE MORE DAMAGE", false},
    {"PAD RIGHT", "USE BIGGER BLAST", false},
    {"PAD DOWN", "USE AN EXTRA SHELL", false},
    {"B", "LEAVE THE MORTAR VIEW. HOLD: END TURN, OR HOLD GROUND", false},
    {"Y", "CYCLE CAMERA", false},
    {"STICKS", "MOVE AND LOOK IN FREE CAMERA", true},
    {"LB/RB", "FREE CAMERA DOWN / UP", true},
    {"VIEW", "SHOW OR HIDE CONTROLS", false},
    {"A", "PLAY AGAIN WHEN OVER", false},
    {"X", "CHANGE LEVEL WHEN OVER", false},
    {"MENU", "PAUSE MENU", false},
};
constexpr ControlLine kPlayStationControls[] = {
    {"LEFT STICK", "DRIVE AND STEER", false},
    {"RIGHT STICK", "TURRET AND GUN, OR MORTAR AIM", false},
    {"L2", "HOLD TO AIM DOWN THE GUN", false},
    {"R2", "FIRE", false},
    {"PAD LEFT", "AIM THE MORTAR, OR BACK TO THE GUN", false},
    {"PAD UP", "USE MORE DAMAGE", false},
    {"PAD RIGHT", "USE BIGGER BLAST", false},
    {"PAD DOWN", "USE AN EXTRA SHELL", false},
    {"CIRCLE", "LEAVE THE MORTAR VIEW. HOLD: END TURN, OR HOLD GROUND", false},
    {"TRIANGLE", "CYCLE CAMERA", false},
    {"STICKS", "MOVE AND LOOK IN FREE CAMERA", true},
    {"L1/R1", "FREE CAMERA DOWN / UP", true},
    {"SHARE", "SHOW OR HIDE CONTROLS", false},
    {"CROSS", "PLAY AGAIN WHEN OVER", false},
    {"SQUARE", "CHANGE LEVEL WHEN OVER", false},
    {"OPTIONS", "PAUSE MENU", false},
};

struct Option { int item; const char* title; const char* description; };
constexpr Option kRootOptions[] = {
    {ItemNewGame, "NEW GAME", "CHOOSE THE LEVEL, PLAYERS AND WEATHER"},
    {ItemOptions, "OPTIONS", "GRAPHICS, SOUND, VIBRATION AND CONTROLS"},
    {ItemHelp, "HELP", "HOW TO PLAY AND WHAT THE CRATES HOLD"},
    {ItemCredits, "CREDITS", "WHO MADE IT, AND LICENCES"},
    {ItemMainMenu, "BACK TO MAIN MENU", "LEAVE THIS GAME"},
    {ItemQuit, "QUIT", "EXIT TO DESKTOP"},
};
constexpr Option kOptions[] = {
    {ItemGraphics, "GRAPHICS", "DISPLAY, SHADOWS, DETAIL AND REFLECTIONS"},
    {ItemSound, "SOUND AND VIBRATION", "HOW LOUD, AND HOW HARD THE CONTROLLER SHAKES"},
    {ItemControls, "CONTROLS", "WHAT EACH KEY OR BUTTON DOES"},
};
// What the Root and Options pages lead to. A new game is started from the main menu, and a
// game goes back there.
std::vector<Option> optionsOn(const State& s) {
    if (s.page == Page::Options) return {std::begin(kOptions), std::end(kOptions)};
    std::vector<Option> options;
    for (const Option& option : kRootOptions)
        if (option.item != (s.mainMenu ? ItemMainMenu : ItemNewGame)) options.push_back(option);
    return options;
}

const char* graphicsLabel(GraphicsRow row) {
    switch (row) {
        case GraphicsRow::Display: return "DISPLAY";
        case GraphicsRow::Dlss: return "NVIDIA DLSS";
        case GraphicsRow::Fsr: return "AMD FSR";
        case GraphicsRow::Resolution: return "RENDER RESOLUTION";
        case GraphicsRow::Shadows: return "SHADOWS";
        case GraphicsRow::TreeShadows: return "TREE SHADOWS";
        case GraphicsRow::BouncedLight: return "BOUNCED LIGHT";
        case GraphicsRow::RayQuality: return "RAY QUALITY";
        case GraphicsRow::AmbientOcclusion: return "AMBIENT OCCLUSION";
        case GraphicsRow::TreeDetail: return "TREE DETAIL";
        case GraphicsRow::Reflections: return "REFLECTIONS";
        case GraphicsRow::AntiAliasing: return "ANTI-ALIASING";
        case GraphicsRow::Glow: return "GLOW";
        case GraphicsRow::Count: break;
    }
    return "";
}
std::string offerValue(const DlssOffer& offer) {
    using Stage = DlssOffer::Stage;
    switch (offer.stage) {
        case Stage::None: break;
        case Stage::Offered: case Stage::FetchingLicence: case Stage::Licence: return "DOWNLOAD";
        case Stage::Fetching: return "DOWNLOADING " + std::to_string(offer.percent) + "%";
        case Stage::Done: return "READY FOR THE NEXT GAME";
        case Stage::Failed: return "DOWNLOAD FAILED";
        case Stage::Unavailable: return "NOT AVAILABLE";
    }
    return "";
}
std::string graphicsValue(GraphicsRow row, const Graphics& g) {
    auto onOff = [](bool v) { return std::string(v ? "ON" : "OFF"); };
    switch (row) {
        case GraphicsRow::Display: return g.fullScreen ? "FULL SCREEN" : "WINDOW";
        case GraphicsRow::Dlss: return dlssName(g.dlss);
        case GraphicsRow::Fsr: return fsrName(g.fsr);
        case GraphicsRow::Resolution: return std::to_string(int(std::lround(g.renderScale * 100))) + "%";
        case GraphicsRow::Shadows: return onOff(g.shadows);
        case GraphicsRow::TreeShadows:
            return g.treeShadowMode == 0 ? "RAY TRACED" : "SHADOW MAPS";
        case GraphicsRow::BouncedLight: return g.bouncedLight >= 2 ? "FULL" : g.bouncedLight == 1 ? "ON" : "OFF";
        case GraphicsRow::RayQuality: return g.rayQuality >= 2 ? "HIGH" : g.rayQuality == 1 ? "MEDIUM" : "LOW";
        case GraphicsRow::AmbientOcclusion: return onOff(g.ambientOcclusion);
        case GraphicsRow::TreeDetail: return g.fullTreeDetail ? "FULL" : "REDUCED";
        case GraphicsRow::Reflections: return onOff(g.reflections);
        case GraphicsRow::AntiAliasing: return g.antiAliasing ? "TAA ON" : "OFF";
        case GraphicsRow::Glow: return onOff(g.glow);
        case GraphicsRow::Count: break;
    }
    return "";
}

const char* soundLabel(SoundRow row) {
    switch (row) {
        case SoundRow::On: return "SOUND";
        case SoundRow::Master: return "MASTER VOLUME";
        case SoundRow::Engine: return "ENGINE";
        case SoundRow::Effects: return "GUNS AND EFFECTS";
        case SoundRow::Vibration: return "VIBRATION";
        case SoundRow::Count: break;
    }
    return "";
}
// The bar of a volume row: from its left end, and how long.
constexpr float kBarX = 230, kBarW = 250;

struct CrateHelp { PowerUpType type; const char* effect; int slot = 0; };  // on the action bar, from 1
std::string itemKey(InputDevice device, int slot) {
    constexpr const char* kWays[] = {"LEFT", "UP", "RIGHT", "DOWN"};
    return device == InputDevice::Keyboard ? "PRESS " + std::to_string(slot) : std::string("D-PAD ") + kWays[slot - 1];
}
constexpr CrateHelp kCrates[] = {
    {PowerUpType::ExtraShell, "NEXT SHOT DOES NOT USE UP YOUR TURN. YOU CAN HOLD SEVERAL.", 4},
    {PowerUpType::IncreasedDamage, "NEXT SHOT DEALS DOUBLE DAMAGE.", 2},
    {PowerUpType::LargerSplash, "NEXT SHOT HAS A 1.5X BLAST RADIUS.", 3},
    {PowerUpType::Mortar, "FIRE FROM ABOVE FOR ONE TURN. WITH MORE DAMAGE, A DIRECT HIT DESTROYS.", 1},
    {PowerUpType::TighterAccuracy, "PERMANENTLY REDUCES SHOT SCATTER."},
    {PowerUpType::MoreFuel, "20 FUEL NOW AND 20 MORE TANK CAPACITY. PERMANENT."},
};
constexpr const char* kHowToPlay[] = {
    "TURN-BASED DUEL AGAINST ONE OTHER TANK: THE COMPUTER'S OR A SECOND PLAYER'S.",
    "ON YOUR TURN, DRIVE (EVERY METRE AND PIVOT BURNS FUEL), THEN AIM THE GUN.",
    "YOUR TURN ENDS WHEN YOU HAVE NO SHELLS LEFT, OR WHEN YOU END IT.",
    "HOLD GROUND: END IT UNSEEN, NOT HAVING FIRED, TO CHOOSE A POWER-UP NEXT TURN,",
    "BUT NOT TWO TURNS RUNNING.",
    "A SIDE HIT TAKES 33% OF A TANK'S HEALTH, THE FRONT 17%, THE REAR 50%, A MORTAR 50%.",
    "A LOW HIT ON THE SIDE DAMAGES THE TRACKS: HALF FUEL NEXT TURN.",
    "NEITHER TANK KNOWS WHERE THE OTHER IS UNLESS IT SEES IT. FIRING GIVES YOU AWAY,",
    "SO MOVE AFTERWARDS. THE EYE AT THE TOP SHOWS WHETHER YOU ARE SPOTTED.",
    "DRIVE OVER A CRATE TO COLLECT THE POWER-UP ITS STENCIL SHOWS:",
};

// These set the resolution and do the smoothing themselves, so those rows go while one is on.
std::vector<GraphicsRow> graphicsRows(const Graphics& g, const DlssOffer& offer) {
    const bool upscaled = (g.dlssModes && g.dlss) || (g.fsrModes && g.fsr);
    std::vector<GraphicsRow> rows;
    for (int i = 0; i < int(GraphicsRow::Count); ++i) {
        const auto row = GraphicsRow(i);
        if (row == GraphicsRow::Dlss && !g.dlssModes && offer.stage == DlssOffer::Stage::None) continue;
        if (row == GraphicsRow::Fsr && !g.fsrModes) continue;
        if (upscaled && (row == GraphicsRow::Resolution || row == GraphicsRow::AntiAliasing)) continue;
        rows.push_back(row);
    }
    return rows;
}

// Panel geometry shared by layout() and draw() so hit rectangles and pixels
// can never disagree.
constexpr float kPanelW = 620, kPad = 24, kTitleH = 60, kFooterH = 32;
constexpr float kButtonH = 48, kButtonGap = 10, kRowH = 30, kRowGap = 4, kLineH = 18;
// Help is the tallest page; these and the panel sitting a little above the middle
// keep it clear of the readings along the bottom of the minimum 700-high canvas.
constexpr float kCreditsTopH = 92, kDlssCreditH = 62;
constexpr float kIconBox = 30, kCrateRowH = 36;
constexpr int kSheetLines = 26;
constexpr float kSheetLineH = 15, kSheetTop = 50, kSheetH = kSheetTop + kSheetLines * kSheetLineH + 26;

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
    const std::vector<GraphicsRow> rows = graphicsRows(s.graphics, s.dlss);
    const std::vector<Option> options = optionsOn(s);
    switch (s.page) {
        case Page::Root: contentH = options.size() * (kButtonH + kButtonGap) - kButtonGap; break;
        case Page::Options: contentH = (options.size() + 1) * (kButtonH + kButtonGap) - kButtonGap; break;
        case Page::Controls: contentH = visibleControlCount(s) * kLineH + kButtonGap + kButtonH; break;
        case Page::Graphics: contentH = rows.size() * (kRowH + kRowGap) - kRowGap + kButtonGap + kButtonH; break;
        case Page::Sound: contentH = int(SoundRow::Count) * (kRowH + kRowGap) - kRowGap + kButtonGap + kButtonH; break;
        case Page::Credits:
            contentH = kCreditsTopH + Credits::libraries().size() * kLineH + (s.about.dlss ? kDlssCreditH : 0) + 2 * (kButtonGap + kButtonH);
            break;
        case Page::Help: contentH = std::size(kHowToPlay) * kLineH + 10 + std::size(kCrates) * kCrateRowH + kButtonGap + kButtonH; break;
        case Page::Dlss: contentH = s.dlss.stage == DlssOffer::Stage::Licence ? kSheetH + 2 * kButtonH + kButtonGap : 90 + 2 * kButtonH + kButtonGap; break;
    }
    float panelH = kTitleH + contentH + kPad + kFooterH;
    // The main menu keeps to the left, clear of the tank in the picture behind it.
    const float middle = (canvas.x - kPanelW) / 2;
    f.panel = {s.mainMenu ? std::min(middle, 72.0f) : middle, (canvas.y - panelH) * .4f, kPanelW, panelH};
    f.contentY = f.panel.y + kTitleH;
    float bx = f.panel.x + kPad, bw = kPanelW - kPad * 2;
    auto back = [&](float y) { f.buttons.push_back({{bx, y, bw, kButtonH}, ItemBack}); };
    switch (s.page) {
        case Page::Root: case Page::Options:
            for (size_t i = 0; i < options.size(); ++i)
                f.buttons.push_back({{bx, f.contentY + i * (kButtonH + kButtonGap), bw, kButtonH}, options[i].item});
            if (s.page == Page::Options) back(f.contentY + options.size() * (kButtonH + kButtonGap));
            break;
        case Page::Controls:
            back(f.contentY + visibleControlCount(s) * kLineH + kButtonGap);
            break;
        case Page::Graphics:
            for (size_t i = 0; i < rows.size(); ++i)
                f.buttons.push_back({{bx, f.contentY + i * (kRowH + kRowGap), bw, kRowH}, ItemGraphicsRow + int(rows[i])});
            back(f.contentY + rows.size() * (kRowH + kRowGap) - kRowGap + kButtonGap);
            break;
        case Page::Sound:
            for (int i = 0; i < int(SoundRow::Count); ++i)
                f.buttons.push_back({{bx, f.contentY + i * (kRowH + kRowGap), bw, kRowH}, ItemSoundRow + i});
            back(f.contentY + int(SoundRow::Count) * (kRowH + kRowGap) - kRowGap + kButtonGap);
            break;
        case Page::Credits: {
            const float y = f.contentY + contentH - 2 * kButtonH - kButtonGap;
            f.buttons.push_back({{bx, y, bw, kButtonH}, ItemLicences});
            back(y + kButtonH + kButtonGap);
            break;
        }
        case Page::Help:
            back(f.contentY + std::size(kHowToPlay) * kLineH + 10 + std::size(kCrates) * kCrateRowH + kButtonGap);
            break;
        case Page::Dlss: {
            const float y = f.contentY + contentH - 2 * kButtonH - kButtonGap, below = y + kButtonH + kButtonGap;
            if (s.dlss.stage == DlssOffer::Stage::Licence) {
                const float half = (bw - kButtonGap) / 2;
                f.buttons.push_back({{bx, f.contentY + kSheetTop - 8, bw, kSheetH - kSheetTop - 2}, ItemDlssText});
                f.buttons.push_back({{bx, y, bw, kButtonH}, ItemDlssAccept});
                f.buttons.push_back({{bx, below, half, kButtonH}, ItemDlssFile});
                f.buttons.push_back({{bx + half + kButtonGap, below, half, kButtonH}, ItemBack});
                break;
            }
            if (s.dlss.stage == DlssOffer::Stage::Fetching) f.buttons.push_back({{bx, y, bw, kButtonH}, ItemDlssStop});
            if (s.dlss.stage == DlssOffer::Stage::Failed) f.buttons.push_back({{bx, y, bw, kButtonH}, ItemDlssAgain});
            back(below);
            break;
        }
    }
    return f;
}

const char* pageTitle(Page page) {
    switch (page) {
        case Page::Root: return "PAUSED";
        case Page::Options: return "OPTIONS";
        case Page::Controls: return "CONTROLS";
        case Page::Graphics: return "GRAPHICS";
        case Page::Sound: return "SOUND AND VIBRATION";
        case Page::Help: return "HELP";
        case Page::Credits: return "CREDITS";
        case Page::Dlss: return "NVIDIA DLSS";
    }
    return "";
}

}  // namespace

int Graphics::*volumeOf(SoundRow row) {
    switch (row) {
        case SoundRow::Master: return &Graphics::masterVolume;
        case SoundRow::Engine: return &Graphics::engineVolume;
        case SoundRow::Effects: return &Graphics::effectsVolume;
        case SoundRow::Vibration: return &Graphics::vibration;
        case SoundRow::On: case SoundRow::Count: break;
    }
    return nullptr;
}

int volumeAt(const Rect& row, float x) {
    const float along = std::clamp((x - row.x - kBarX) / kBarW, 0.0f, 1.0f);
    return int(std::lround(along * 100 / kVolumeStep)) * kVolumeStep;
}

std::vector<std::string> wrapped(std::string_view text) {
    std::vector<std::string> lines(1);
    std::string word;
    const float most = kPanelW - 2 * kPad - 24;
    const auto place = [&] {
        if (word.empty()) return;
        std::string longer = lines.back().empty() ? word : lines.back() + ' ' + word;
        if (textWidth(longer, small) > most && !lines.back().empty()) lines.push_back(word);
        else lines.back() = std::move(longer);
        word.clear();
    };
    constexpr struct { std::string_view from, to; } kOthers[] = {
        {"\xe2\x80\x99", "'"}, {"\xe2\x80\x98", "'"}, {"\xe2\x80\x9c", "\""}, {"\xe2\x80\x9d", "\""}, {"\xe2\x84\xa2", "(TM)"}, {"\xc2\xa9", "(C)"}, {"\xc2\xae", "(R)"}};
    for (size_t i = 0; i < text.size(); ++i) {
        const char letter = text[i];
        if (letter == '\n') {
            place();
            // Never more than one empty line together.
            if (!lines.back().empty()) lines.emplace_back();
            else if (lines.size() > 1 && !lines[lines.size() - 2].empty()) lines.emplace_back();
        } else if (letter == ' ' || letter == '\t' || letter == '\r') place();
        else if (static_cast<unsigned char>(letter) < 128) word += char(std::toupper(static_cast<unsigned char>(letter)));
        else for (const auto& other : kOthers)
            if (text.substr(i, other.from.size()) == other.from) {
                word += other.to;
                i += other.from.size() - 1;
                break;
            }
    }
    place();
    while (lines.size() > 1 && lines.back().empty()) lines.pop_back();
    return lines;
}

int sheets(const DlssOffer& offer) { return std::max(1, int(offer.lines.size() + kSheetLines - 1) / kSheetLines); }

const char* dlssName(int mode) {
    constexpr const char* kNames[] = {"OFF", "AUTO", "QUALITY", "BALANCED", "PERFORMANCE", "ULTRA PERFORMANCE", "DLAA"};
    return mode >= 0 && mode < int(std::size(kNames)) ? kNames[mode] : "";
}

const char* fsrName(int mode) {
    constexpr const char* kNames[] = {"OFF", "QUALITY", "BALANCED", "PERFORMANCE", "ULTRA PERFORMANCE", "NATIVE AA"};
    return mode >= 0 && mode < int(std::size(kNames)) ? kNames[mode] : "";
}

std::span<const ControlLine> controlLines(InputDevice device) {
    switch (device) {
        case InputDevice::Keyboard: break;
        case InputDevice::Xbox: return kXboxControls;
        case InputDevice::PlayStation: return kPlayStationControls;
    }
    return kControls;
}

Parent parentOf(Page page) {
    switch (page) {
        case Page::Options: return {Page::Root, ItemOptions};
        case Page::Controls: return {Page::Options, ItemControls};
        case Page::Graphics: return {Page::Options, ItemGraphics};
        case Page::Sound: return {Page::Options, ItemSound};
        case Page::Help: return {Page::Root, ItemHelp};
        case Page::Credits: return {Page::Root, ItemCredits};
        case Page::Dlss: return {Page::Graphics, ItemGraphicsRow + int(GraphicsRow::Dlss)};
        case Page::Root: break;
    }
    return {Page::Root, ItemQuit};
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
    c.rect(0, 0, c.size.x, c.size.y, panel, s.mainMenu ? .25f : .55f);
    c.rect(f.panel.x, f.panel.y, f.panel.w, f.panel.h, panel, .95f);
    const bool mainRoot = s.mainMenu && s.page == Page::Root;
    c.text(mainRoot ? "TANKS" : pageTitle(s.page), f.panel.x + kPad, f.panel.y + 22, heading, white);
    for (size_t i = 0; i < f.buttons.size(); ++i) {
        const Rect& r = f.buttons[i].rect;
        c.button(r.x, r.y, r.w, r.h, int(i) == s.focus, int(i) == s.hovered);
    }

    float x = f.panel.x + kPad, y = f.contentY;
    switch (s.page) {
        case Page::Root: case Page::Options: {
            const std::vector<Option> options = optionsOn(s);
            for (size_t i = 0; i < options.size(); ++i) {
                const Rect& r = f.buttons[i].rect;
                bool active = int(i) == s.focus;
                c.text(options[i].title, r.x + 18, r.y + 10, body, active ? accent : white);
                c.text(options[i].description, r.x + 18, r.y + 29, small, grey);
            }
            break;
        }
        case Page::Controls:
            for (const auto& line : controlLines(s.device)) {
                if (s.matchActive && line.freeCameraOnly) continue;
                c.text(line.key, x, y + 3, small, accent);
                c.text(line.action, x + 110, y + 3, small, white);
                y += kLineH;
            }
            break;
        case Page::Graphics:
            for (size_t i = 0; i + 1 < f.buttons.size(); ++i) {
                const auto row = GraphicsRow(f.buttons[i].item - ItemGraphicsRow);
                const Rect& r = f.buttons[i].rect;
                c.text(graphicsLabel(row), r.x + 18, r.y + 9, body, white);
                const bool offered = row == GraphicsRow::Dlss && !s.graphics.dlssModes;
                std::string value = offered ? offerValue(s.dlss) : graphicsValue(row, s.graphics);
                bool on = value != "OFF" && value != "REDUCED";
                c.right(value, r.x + r.w - 18, r.y + 9, body, on ? white : grey);
                if (row == GraphicsRow::Display) c.text("ALT+ENTER", r.x + r.w - 190, r.y + 11, small, grey);
            }
            break;
        case Page::Sound:
            for (size_t i = 0; i + 1 < f.buttons.size(); ++i) {
                const auto row = SoundRow(f.buttons[i].item - ItemSoundRow);
                const Rect& r = f.buttons[i].rect;
                const auto volume = volumeOf(row);
                const bool works = s.graphics.sound || !volume || row == SoundRow::Vibration;
                const glm::vec3 ink = works ? white : grey;
                c.text(soundLabel(row), r.x + 18, r.y + 9, body, ink);
                if (volume) {
                    const int percent = s.graphics.*volume;
                    c.rect(r.x + kBarX, r.y + kRowH / 2 - 2, kBarW, 4, grey, .45f);
                    c.rect(r.x + kBarX, r.y + kRowH / 2 - 2, kBarW * percent / 100, 4, ink);
                    c.rect(r.x + kBarX + kBarW * percent / 100 - 3, r.y + 7, 6, kRowH - 14, int(i) == s.focus && works ? accent : ink);
                    c.right(std::to_string(percent) + "%", r.x + r.w - 18, r.y + 9, body, ink);
                } else c.right(s.graphics.sound ? "ON" : "OFF", r.x + r.w - 18, r.y + 9, body, s.graphics.sound ? white : grey);
            }
            break;
        case Page::Credits: {
            std::string version = s.about.version;
            for (char& letter : version) letter = char(std::toupper(static_cast<unsigned char>(letter)));
            c.text("TANKS", x, y + 2, body, white);
            c.text(version, x + 70, y + 4, small, grey);
            c.text(Credits::kCopyright, x, y + 24, small, white);
            c.text(Credits::kTerms, x, y + 42, small, white);
            c.right(Credits::kSource, x + kPanelW - 2 * kPad, y + 42, small, grey);
            y += kCreditsTopH;
            c.text("BUILT WITH", x, y - 20, small, accent);
            for (const auto& library : Credits::libraries()) {
                c.text(library.name, x, y + 3, small, white);
                c.text(library.use, x + 220, y + 3, small, grey);
                c.right(library.licence, x + kPanelW - 2 * kPad, y + 3, small, grey);
                y += kLineH;
            }
            if (s.about.dlss) {
                c.text(Credits::kDlss, x, y + 12, small, white);
                c.text("DOWNLOADED BY YOU, AND USED UNDER THE NVIDIA RTX SDKS LICENCE.", x, y + 29, small, grey);
                c.text(Credits::kDlssMarks, x, y + 46, small, grey);
            }
            const Rect& r = f.buttons.front().rect;
            c.centered("OPEN THE LICENCES IN FULL", r.x + r.w / 2, r.y + 18, body, white);
            break;
        }
        case Page::Help:
            for (const char* line : kHowToPlay) { c.text(line, x, y + 3, small, white); y += kLineH; }
            y += 10;
            for (const auto& crate : kCrates) {
                const float top = y + (kCrateRowH - kIconBox) / 2;
                c.rect(x, top, kIconBox, kIconBox, glm::vec3(.42f, .31f, .18f));  // wood
                PowerUpIcon::draw(c, glm::vec2(x, top) + kIconBox / 2, kIconBox * .42f, crate.type);
                c.text(PowerUpIcon::name(crate.type), x + kIconBox + 14, y + 5, body, white);
                const std::string effect = crate.slot ? std::string(crate.effect) + " " + itemKey(s.device, crate.slot) + "." : crate.effect;
                c.text(effect, x + kIconBox + 14, y + 22, small, grey);
                y += kCrateRowH;
            }
            break;
        case Page::Dlss: {
            using Stage = DlssOffer::Stage;
            const DlssOffer& offer = s.dlss;
            const auto label = [&](int item, const char* words, glm::vec3 ink = white) {
                for (const Button& b : f.buttons) if (b.item == item) c.centered(words, b.rect.x + b.rect.w / 2, b.rect.y + 18, body, ink);
            };
            switch (offer.stage) {
                case Stage::Licence: {
                    c.text("DLSS BELONGS TO NVIDIA AND IS NOT PART OF THIS GAME. IF YOU ACCEPT THEIR LICENCE,", x, y, small, white);
                    if (offer.endedBadly) c.text("IT IS TRIED AGAIN. LAST TIME, THE GAME ENDED WHILE DLSS WAS STARTING.", x, y + 16, small, warn);
                    else c.text("IT IS DOWNLOADED FOR YOU FROM NVIDIA'S RELEASE ON GITHUB: 32 MB.", x, y + 16, small, white);
                    y += kSheetTop;
                    const int sheet = std::clamp(offer.sheet, 0, sheets(offer) - 1);
                    for (int i = 0; i < kSheetLines; ++i) {
                        const size_t line = size_t(sheet * kSheetLines + i);
                        if (line < offer.lines.size()) c.text(offer.lines[line], x + 12, y + i * kSheetLineH, small, white);
                    }
                    c.centered("PAGE " + std::to_string(sheet + 1) + " OF " + std::to_string(sheets(offer)), f.panel.x + kPanelW / 2, y + kSheetLines * kSheetLineH + 2, small, accent);
                    label(ItemDlssAccept, "ACCEPT THE LICENCE AND DOWNLOAD");
                    label(ItemDlssFile, "OPEN IT AS A FILE");
                    break;
                }
                case Stage::Fetching: {
                    const float width = kPanelW - 2 * kPad;
                    c.text("DOWNLOADING FROM NVIDIA'S RELEASE ON GITHUB. YOU CAN GO ON PLAYING.", x, y, small, white);
                    c.rect(x, y + 34, width, 8, grey, .45f);
                    c.rect(x, y + 34, width * offer.percent / 100, 8, accent);
                    c.right(std::to_string(offer.percent) + "%", x + width, y + 52, body, white);
                    label(ItemDlssStop, "STOP");
                    break;
                }
                case Stage::Done:
                    c.text("NVIDIA'S FILES ARE HERE, AND ARE THE RIGHT ONES.", x, y, small, white);
                    c.text("START A NEW GAME, AND NVIDIA DLSS CAN BE TURNED ON IN THE GRAPHICS MENU.", x, y + 20, small, white);
                    break;
                case Stage::Failed: case Stage::Unavailable: {
                    c.text(offer.stage == Stage::Failed ? "THE DOWNLOAD DID NOT WORK. NOTHING ELSE IN THE GAME IS AFFECTED."
                                                        : "NVIDIA'S FILES ARE HERE BUT DLSS CANNOT BE USED. THE REST OF THE GAME IS NOT AFFECTED.", x, y, small, white);
                    const std::vector<std::string> why = wrapped(offer.why);
                    for (size_t i = 0; i < std::min<size_t>(why.size(), 3); ++i) c.text(why[i], x, y + 24 + i * 16, small, warn);
                    label(ItemDlssAgain, "TRY AGAIN");
                    break;
                }
                case Stage::None: case Stage::Offered: case Stage::FetchingLicence:
                    c.text("FETCHING NVIDIA'S LICENCE FOR YOU TO READ.", x, y, small, white);
                    break;
            }
            break;
        }
    }
    const Rect& back = f.buttons.back().rect;
    if (s.page != Page::Root) c.centered("BACK", back.x + back.w / 2, back.y + 18, body, white);
    const std::string hint = (mainRoot ? std::string() : std::string(names.back) + (s.page == Page::Root ? "  RESUME      " : "  BACK      ")) +
                             names.move + "  MOVE      " + (s.page == Page::Sound ? "LEFT / RIGHT  CHANGE      "
                              : s.page == Page::Dlss && s.dlss.stage == DlssOffer::Stage::Licence ? "LEFT / RIGHT  TURN PAGE      " : "") + names.select + "  SELECT";
    c.text(hint, f.panel.x + kPad, f.panel.y + f.panel.h - kFooterH + 8, small, grey);
}
}
