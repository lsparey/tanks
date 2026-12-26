#pragma once

#include <array>
#include <string>
#include <string_view>

#include <glm/glm.hpp>

#include "../render/HudGeometry.h"

// What the player sees while a map loads: every stage, how long finished ones
// took, and what the current one is doing. Holds no clock or GPU state; the
// caller passes the seconds since loading began.
class LoadingScreen {
public:
    enum class Stage { Tanks, Terrain, Textures, Land, Trees, Ground, Lighting };
    static constexpr int kStageCount = 7;

    // Advanced terrain simulates erosion, which then dominates the wait.
    // summary describes the chosen game, such as its seed.
    void start(bool advancedTerrain, std::string summary);

    // Reports work about to happen. Starting a stage finishes those before it.
    // fraction is how much of the stage is done; pass a negative one when that
    // is unknown and no percentage should be shown.
    // Returns whether anything shown has changed, so callers can poll freely.
    bool update(Stage stage, float fraction, std::string_view detail, double seconds);
    void finish(double seconds);

    // Overall share done, weighted by how long stages really take. Never falls,
    // even if the terrain has to start again with another map.
    float progress() const { return progress_; }
    int current() const { return current_; }
    const std::string& detail() const { return detail_; }

    // Adds the screen to hud, laid out for a window of this size in pixels.
    void draw(HudGeometry& hud, glm::vec2 extent) const;

    static std::string_view name(Stage stage);

private:
    std::array<float, kStageCount> weights_{};
    std::array<double, kStageCount> took_{};
    int current_ = 0;
    float fraction_ = 0.0f;
    float progress_ = 0.0f;
    double stageStart_ = 0.0, seconds_ = 0.0;
    std::string summary_, detail_;
};
