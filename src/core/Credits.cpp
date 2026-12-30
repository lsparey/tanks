#include "Credits.h"

#include <cctype>

#include "HudCanvas.h"

namespace Credits {
using namespace HudStyle;

std::span<const Library> libraries() {
    static constexpr Library kLibraries[] = {
        {"GLFW", "WINDOW, KEYBOARD AND CONTROLLERS", "ZLIB"},
        {"GLM", "MATHEMATICS", "MIT"},
        {"ASSIMP", "LOADING MODELS", "BSD"},
        {"MINIAUDIO", "SOUND", "PUBLIC DOMAIN"},
        {"STB", "PICTURES", "MIT"},
        {"AMD FSR 3.1", "LARGER PICTURES FROM FEWER PIXELS", "MIT"},
        {"ZLIB, MINIZIP, KUBA ZIP", "USED BY ASSIMP", "ZLIB AND MIT"},
        {"PUGIXML, RAPIDJSON", "USED BY ASSIMP", "MIT"},
        {"POLY2TRI, CLIPPER, UTF8-CPP", "USED BY ASSIMP", "BSD AND BOOST"},
    };
    return kLibraries;
}

void drawSplash(HudGeometry& hud, glm::vec2 viewportPixels, const About& about, float hidden) {
    if (viewportPixels.x <= 0 || viewportPixels.y <= 0) return;
    HudCanvas c(hud, viewportPixels);
    constexpr float kLeft = 56, kFoot = 74;
    // Shade behind the title, which is as white as the clouds, fading out to the right.
    constexpr int kSteps = 48;
    for (int i = 0; i < kSteps; ++i) {
        const float left = 1 - float(i) / kSteps, width = c.size.x * .62f / kSteps;
        c.rect(i * width, 0, width, c.size.y - kFoot, panel, .72f * left * left * (3 - 2 * left));
    }
    c.rect(kLeft, 92, 4, 128, accent);
    c.text("TANKS", kLeft + 26, 92, 13, white);
    c.text("A TURN-BASED DUEL", kLeft + 28, 202, heading, white);

    const float foot = c.size.y - kFoot;
    c.rect(0, foot, c.size.x, kFoot, panel, .82f);
    std::string version = about.version;
    for (char& letter : version) letter = char(std::toupper(static_cast<unsigned char>(letter)));
    c.text(std::string(kCopyright) + "   " + kTerms, kLeft, foot + 16, small, white);
    c.right(version, c.size.x - kLeft, foot + 16, small, grey);
    if (about.dlss) c.text(std::string(kDlss) + "   " + kDlssMarks, kLeft, foot + 42, small, grey);
    else c.text(kSource, kLeft, foot + 42, small, grey);
    if (hidden > 0) hud.addQuad({0, 0}, {1, 1}, glm::vec3(0), hidden);
}
}
