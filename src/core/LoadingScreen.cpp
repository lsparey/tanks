#include "LoadingScreen.h"

#include "HudCanvas.h"

#include <algorithm>
#include <cstdio>
#include <cmath>
#include <numeric>
#include <tuple>
#include <utility>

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
    using namespace HudStyle;
    // Same column as the start menu, so one follows the other.
    constexpr float left = 232, right = 792;
    HudCanvas c(hud, extent, {1024, 810});

    c.text("LOADING", left, 212, heading, white);
    c.right(format("%.0f%%", progress_ * 100.0f), right, 212, heading, accent);
    c.text(summary_, left, 244, small, grey);
    c.rect(left, 270, right - left, 6, raised);
    if (progress_ > 0.0f) c.rect(left, 270, (right - left) * progress_, 6, accent);
    c.text(detail_, left, 292, small, white);

    for (int i = 0; i < kStageCount; ++i) {
        const float y = 344.0f + i * 28.0f;
        const bool done = i < current_, active = i == current_;
        c.rect(left, y + 1, 3, 10, active ? accent : done ? grey : raised);
        c.text(kNames[i], left + 18, y, body, done ? grey : active ? white : dim);
        if (done) c.right(format("%.1f S", took_[i]), right, y, body, grey);
        if (active && fraction_ >= 0.0f) c.right(format("%.0f%%", fraction_ * 100.0f), right, y, body, white);
    }
    c.right(format("%.0f S SO FAR", seconds_), right, 344.0f + kStageCount * 28.0f + 10.0f, small, dim);
}
