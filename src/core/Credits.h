#pragma once

#include <span>
#include <string>

#include <glm/glm.hpp>

#include "../render/HudGeometry.h"

// Who made what is in the game, as the splash screen and the pause menu's credits page say it.
// The licences in full are in LICENCES.txt beside a packaged game (cmake/Licences.cmake).
namespace Credits {
struct About {
    std::string version;
    bool dlss = false;  // this build has NVIDIA's DLSS in it, whether or not the card can use it
};

struct Library { const char* name; const char* use; const char* licence; };
std::span<const Library> libraries();

inline constexpr const char* kCopyright = "(C) 2026 LUKE SPAREY";
inline constexpr const char* kTerms = "FREE AND OPEN SOURCE UNDER THE MIT LICENCE";
inline constexpr const char* kSource = "GITHUB.COM/LSPAREY/TANKS";
inline constexpr const char* kDlss = "INCLUDES NVIDIA DLSS (C) NVIDIA CORPORATION";
inline constexpr const char* kDlssMarks = "NVIDIA AND DLSS ARE TRADEMARKS OF NVIDIA CORPORATION IN THE U.S. AND OTHER COUNTRIES";

// The splash screen's lettering, over its picture. How much is hidden by black: 1 all of it.
void drawSplash(HudGeometry& hud, glm::vec2 viewportPixels, const About& about, float hidden);
}
