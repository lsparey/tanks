#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "PauseMenu.h"

// Times the graphics card with one graphics setting changed at a time, by itself (--measure).
// For computers we cannot sit in front of: it is started, left alone, and sends back a file.
// This decides what to draw next and keeps the figures; Application does the drawing.
class SettingsProfile {
public:
    struct Step {
        std::string name;
        std::string view;  // one of --view's
        PauseMenu::Graphics graphics;
    };
    enum Part { Total, Scene, TreeShadows, Ground, Foreground, Scenery, Effects, Screen, PartCount };
    using Timings = std::array<double, PartCount>;

    explicit SettingsProfile(const PauseMenu::Graphics& usual);

    const std::vector<Step>& steps() const { return steps_; }
    bool finished() const { return results_.size() == steps_.size(); }
    size_t current() const { return results_.size(); }
    const Step& step() const { return steps_.at(current()); }

    // One frame of the current step, and how long it took from the last. True once the step
    // has enough and the next should be set up. gpu is empty until the card has answered.
    bool add(double frameMs, const std::optional<Timings>& gpu, uint32_t width, uint32_t height);
    // The computer, then a line for every step so far.
    std::string report(const std::string& about) const;

private:
    struct Result { Timings mean{}; double slowest = 0, frameMs = 0; uint32_t width = 0, height = 0; int frames = 0; };

    std::vector<Step> steps_;
    std::vector<Result> results_;
    Result sum_;
    int settling_ = 0;
    double settlingMs_ = 0;
};

// Opens it in whatever the system reads text with, where there is an easy way to.
void showTextFile(const std::filesystem::path& file);
