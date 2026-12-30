#include "SettingsProfile.h"

#include <algorithm>
#include <iomanip>
#include <sstream>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#else
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {
// Long enough for lighting history, the ground's stored light (48 frames) and the card's own
// clock speed to settle, then for a steady average.
constexpr int kSettleFrames = 90, kFrames = 60;
constexpr double kSettleMs = 700, kMs = 1500;
}

SettingsProfile::SettingsProfile(const PauseMenu::Graphics& usual) {
    using G = PauseMenu::Graphics;
    G most = usual;
    most.treeShadowMode = 0;
    most.bouncedLight = 2;
    most.rayQuality = 2;
    most.renderScale = 1.0f;
    most.fullTreeDetail = true;
    // From under trees, where shade and bounced light matter most, and over open country.
    for (const char* view : {"tank-side", "landscape"}) {
        auto with = [&](const char* name, G g, auto change) {
            change(g);
            steps_.push_back({name, view, g});
        };
        with("usual", usual, [](G&) {});
        with("render resolution 100%", usual, [](G& g) { g.renderScale = 1.0f; });
        with("bounced light on", usual, [](G& g) { g.bouncedLight = 1; });
        with("bounced light full", usual, [](G& g) { g.bouncedLight = 2; });
        with("ray traced tree shadows", usual, [](G& g) { g.treeShadowMode = 0; });
        with("ray quality high", usual, [](G& g) { g.rayQuality = 2; });
        with("full tree detail", usual, [](G& g) { g.fullTreeDetail = true; });
        with("no reflections", usual, [](G& g) { g.reflections = false; });
        with("no ambient occlusion", usual, [](G& g) { g.ambientOcclusion = false; });
        with("no shadows", usual, [](G& g) { g.shadows = false; });
        with("most", most, [](G&) {});
        with("most, no bounced light", most, [](G& g) { g.bouncedLight = 0; });
        with("most, tree shadow maps", most, [](G& g) { g.treeShadowMode = 1; });
        with("most, ray quality medium", most, [](G& g) { g.rayQuality = 1; });
        with("most, usual tree detail", most, [](G& g) { g.fullTreeDetail = false; });
        // What upscaling from fewer pixels, as DLSS does, would leave to draw.
        with("most, render resolution 67%", most, [](G& g) { g.renderScale = 0.67f; });
        with("most, render resolution 50%", most, [](G& g) { g.renderScale = 0.5f; });
        if (usual.dlssModes) {
            with("DLSS quality", usual, [](G& g) { g.dlss = 2; });
            with("DLSS performance", usual, [](G& g) { g.dlss = 4; });
            with("most, DLAA", most, [](G& g) { g.dlss = 6; });
            with("most, DLSS quality", most, [](G& g) { g.dlss = 2; });
            with("most, DLSS balanced", most, [](G& g) { g.dlss = 3; });
            with("most, DLSS performance", most, [](G& g) { g.dlss = 4; });
            with("most, DLSS ultra performance", most, [](G& g) { g.dlss = 5; });
        }
        if (usual.fsrModes) {
            with("FSR quality", usual, [](G& g) { g.fsr = 1; });
            with("most, FSR native", most, [](G& g) { g.fsr = 5; });
            with("most, FSR quality", most, [](G& g) { g.fsr = 1; });
            with("most, FSR performance", most, [](G& g) { g.fsr = 3; });
        }
        // The same as the first; if they differ, something else was going on.
        with("usual again", usual, [](G&) {});
    }
}

bool SettingsProfile::add(double frameMs, const std::optional<Timings>& gpu, uint32_t width, uint32_t height) {
    if (finished()) return false;
    if (settling_ < kSettleFrames || settlingMs_ < kSettleMs) {
        ++settling_;
        settlingMs_ += frameMs;
        return false;
    }
    if (!gpu) return false;
    for (size_t i = 0; i < PartCount; ++i) sum_.mean[i] += (*gpu)[i];
    sum_.slowest = std::max(sum_.slowest, (*gpu)[Total]);
    sum_.frameMs += frameMs;
    sum_.width = width;
    sum_.height = height;
    if (++sum_.frames < kFrames || sum_.frameMs < kMs) return false;
    for (double& part : sum_.mean) part /= sum_.frames;
    sum_.frameMs /= sum_.frames;
    results_.push_back(sum_);
    sum_ = {};
    settling_ = 0;
    settlingMs_ = 0;
    return true;
}

std::string SettingsProfile::report(const std::string& about) const {
    std::ostringstream text;
    text << about << "\nTimes are milliseconds a frame on the graphics card; \"frame\" is the whole frame, screen waits included.\n";
    if (!finished()) text << "Stopped early: " << results_.size() << " of " << steps_.size() << " measured.\n";
    text << std::fixed << std::setprecision(2);
    std::string view;
    for (size_t i = 0; i < results_.size(); ++i) {
        const Result& r = results_[i];
        if (steps_[i].view != view) {
            view = steps_[i].view;
            text << '\n' << std::left << std::setw(30) << view << std::right;
            for (const char* name : {"total", "slowest", "frame", "scene", "tree shd", "ground", "front", "scenery", "effects", "screen"})
                text << std::setw(9) << name;
            text << "  drawn at\n";
        }
        text << std::left << std::setw(30) << steps_[i].name << std::right << std::setw(9) << r.mean[Total] << std::setw(9) << r.slowest
             << std::setw(9) << r.frameMs;
        for (size_t part = Scene; part < PartCount; ++part) text << std::setw(9) << r.mean[part];
        text << "  " << r.width << 'x' << r.height << '\n';
    }
    return text.str();
}

void showTextFile(const std::filesystem::path& file) {
#ifdef _WIN32
    ShellExecuteW(nullptr, L"open", file.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#else
    const std::string name = file.string();
    std::string program = "xdg-open";
    char* arguments[] = {program.data(), const_cast<char*>(name.c_str()), nullptr};
    // Through a child that ends at once, so that nothing is left to wait for.
    if (const pid_t child = fork(); child == 0) {
        pid_t opened;
        _exit(posix_spawnp(&opened, program.c_str(), nullptr, nullptr, arguments, environ));
    } else if (child > 0) {
        waitpid(child, nullptr, 0);
    }
#endif
}
