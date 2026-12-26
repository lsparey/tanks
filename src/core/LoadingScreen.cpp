#include "LoadingScreen.h"

#include <algorithm>
#include <cstdio>
#include <cmath>
#include <numeric>
#include <tuple>

namespace {
constexpr std::array<std::string_view, LoadingScreen::kStageCount> kNames = {
    "TANKS", "TERRAIN", "TEXTURES", "WATER AND ROCKS", "TREES", "GROUND AND GRASS", "LIGHTING"};
// Seconds each stage took in a debug build on the development laptop. Only
// their proportions matter. Erosion varies most by map, from 8 to 24 s.
constexpr std::array<float, LoadingScreen::kStageCount> kSeconds = {0.35f, 0.05f, 2.3f, 0.5f, 5.0f, 0.5f, 0.2f};
constexpr float kAdvancedTerrainSeconds = 13.0f;

std::string format(const char* pattern, double value) {
    char text[32];
    std::snprintf(text, sizeof(text), pattern, value);
    return text;
}
}  // namespace

std::string_view LoadingScreen::name(Stage stage) { return kNames[static_cast<size_t>(stage)]; }

void LoadingScreen::start(bool advancedTerrain, std::string summary) {
    *this = {};
    summary_ = std::move(summary);
    weights_ = kSeconds;
    if (advancedTerrain) weights_[static_cast<size_t>(Stage::Terrain)] = kAdvancedTerrainSeconds;
    float total = std::accumulate(weights_.begin(), weights_.end(), 0.0f);
    for (float& weight : weights_) weight /= total;
}

bool LoadingScreen::update(Stage stage, float fraction, std::string_view detail, double seconds) {
    auto shown = [&] {
        auto percent = [](float share) { return std::lround(share * 100.0f); };
        return std::tuple(current_, percent(fraction_), percent(progress_), std::lround(seconds_), detail_);
    };
    const auto before = shown();
    int next = static_cast<int>(stage);
    if (next > current_) {
        took_[current_] = seconds - stageStart_;
        stageStart_ = seconds;
        current_ = next;
    }
    fraction_ = std::min(fraction, 1.0f);
    detail_ = detail;
    seconds_ = seconds;
    float earlier = std::accumulate(weights_.begin(), weights_.begin() + current_, 0.0f);
    progress_ = std::clamp(earlier + weights_[current_] * std::max(fraction_, 0.0f), progress_, 1.0f);
    return shown() != before;
}

void LoadingScreen::finish(double seconds) {
    if (current_ < kStageCount) took_[current_] = seconds - stageStart_;
    current_ = kStageCount;
    seconds_ = seconds;
    progress_ = 1.0f;
    detail_ = "READY";
}

void LoadingScreen::draw(HudGeometry& hud, glm::vec2 extent) const {
    // Same column and colours as the terrain menu, so one follows the other.
    constexpr float width = 1024, height = 810, left = 232, right = 792;
    const glm::vec3 white(.95f, .96f, .97f), muted(.62f, .66f, .70f), dim(.32f, .35f, .38f);
    const glm::vec3 accent(.38f, .79f, .76f), track(.16f, .17f, .18f);
    float scale = std::min(extent.x / width, extent.y / height);
    glm::vec2 unit(2 * scale / extent.x, 2 * scale / extent.y);
    auto point = [&](float x, float y) {
        return glm::vec2((x - width * .5f) * unit.x, (height * .5f - y) * unit.y);
    };
    auto quad = [&](float x, float y, float w, float h, glm::vec3 color) {
        hud.addQuad(point(x + w * .5f, y + h * .5f), {w * .5f * unit.x, h * .5f * unit.y}, color);
    };
    auto text = [&](std::string_view label, float x, float y, float size, glm::vec3 color) {
        hud.addText(label, point(x, y), unit * size, color);
    };
    auto textRight = [&](std::string_view label, float y, float size, glm::vec3 color) {
        text(label, right - (label.size() * 6.0f - 1.0f) * size, y, size, color);
    };

    text("LOADING", left, 214, 2.2f, white);
    textRight(format("%.0f%%", progress_ * 100.0f), 214, 2.2f, accent);
    text(summary_, left, 246, 1.2f, muted);
    quad(left, 274, right - left, 10, track);
    if (progress_ > 0.0f) quad(left, 274, (right - left) * progress_, 10, accent);
    text(detail_, left, 300, 1.3f, white);

    for (int i = 0; i < kStageCount; ++i) {
        float y = 350.0f + i * 28.0f;
        bool done = i < current_, active = i == current_;
        quad(left, y, 10, 10, done || active ? accent : track);
        if (active) quad(left + 2, y + 2, 6, 6, {.05f, .05f, .06f});
        text(kNames[i], left + 24, y, 1.4f, done ? muted : active ? white : dim);
        if (done) textRight(format("%.1f S", took_[i]), y, 1.4f, muted);
        if (active && fraction_ >= 0.0f) textRight(format("%.0f%%", fraction_ * 100.0f), y, 1.4f, accent);
    }
    textRight(format("%.0f S SO FAR", seconds_), 350.0f + kStageCount * 28.0f + 10.0f, 1.1f, dim);
}
