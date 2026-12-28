#include "core/LoadingScreen.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

int main() {
    using Stage = LoadingScreen::Stage;
    LoadingScreen original, advanced;
    original.start(false, "ORIGINAL TERRAIN - SEED 1");
    advanced.start(true, "ADVANCED TERRAIN - MIXED - SEED 4294967295 - 1V1 MATCH - MEDIUM");
    require(original.progress() == 0.0f, "Starts empty");

    // Erosion is most of an advanced load and almost none of an original one.
    original.update(Stage::Textures, 0, "", 1);
    advanced.update(Stage::Textures, 0, "", 1);
    require(original.progress() < 0.1f && advanced.progress() > 0.5f, "Stages are weighted by real time");

    // A second map restarts the terrain, but the bar must not go back.
    advanced.start(true, "X");
    advanced.update(Stage::Terrain, 0.9f, "A", 5);
    float reached = advanced.progress();
    advanced.update(Stage::Terrain, 0.1f, "B", 6);
    require(advanced.progress() == reached && advanced.detail() == "B", "Progress never falls");
    advanced.update(Stage::Trees, -1, "C", 7);
    require(advanced.progress() > reached && advanced.current() == int(Stage::Trees), "Stages can be skipped");
    advanced.update(Stage::Terrain, 0, "LATE", 8);
    require(advanced.current() == int(Stage::Trees), "Stages never go back");
    require(!advanced.update(Stage::Trees, 0, "LATE", 8.1), "An unchanged screen needs no redraw");
    require(advanced.update(Stage::Trees, 0.5f, "LATE", 8.1), "A changed one does");
    advanced.finish(9);
    require(advanced.progress() == 1.0f && advanced.current() == LoadingScreen::kStageCount, "Finishes full");

    // Every state must fit the window at any shape.
    for (glm::vec2 extent : {glm::vec2(1280, 720), glm::vec2(640, 900), glm::vec2(2560, 1080)})
        for (int stage = 0; stage <= LoadingScreen::kStageCount; ++stage) {
            LoadingScreen screen;
            screen.start(true, "ADVANCED TERRAIN - RIDGES - SEED 4294967295 - 1V1 MATCH - MEDIUM");
            screen.update(Stage::Tanks, 0, "", 0);
            if (stage == LoadingScreen::kStageCount) screen.finish(1234);
            else screen.update(Stage(stage), 1, "MAP 2 OF 8: THE LAST ONE HAD NO FAIR ROUTE BETWEEN THE TANKS", 1234);
            HudGeometry hud;
            hud.begin();
            screen.draw(hud, extent);
            require(hud.missingGlyphs() == 0, "Uses only letters that exist");
            require(!hud.vertices().empty() && hud.vertices().size() < HudGeometry::kMaxVertices, "Fits the buffer");
            float column = 0.55f * std::min(extent.x / 1024, extent.y / 810) * 1024 / extent.x + 0.01f;
            for (const auto& vertex : hud.vertices())
                require(std::abs(vertex.position.x) <= column && std::abs(vertex.position.y) <= 1, "Fits its column");
        }
}
