#include "core/SettingsProfile.h"

#include <cstdlib>
#include <iostream>
#include <set>
#include <string>

namespace {
void require(bool ok, const char* what) {
    if (!ok) { std::cerr << what << '\n'; std::exit(1); }
}
}

int main() {
    SettingsProfile profile{PauseMenu::Graphics{}};
    std::set<std::string> names;
    for (const auto& step : profile.steps()) require(names.insert(step.view + step.name).second, "Each step is told apart in the report");

    SettingsProfile::Timings slow{}, right{};
    slow.fill(500);
    right.fill(4);
    int frames = 0;
    while (!profile.add(5, slow, 100, 50)) {
        // The frames just after a change are not the setting's own.
        if (++frames == 140) slow = right;
        require(frames < 10000, "A step ends");
    }
    require(profile.current() == 1, "and the next begins");
    const std::string early = profile.report("A computer");
    require(early.find("A computer") == 0 && early.find("Stopped early: 1 of") != std::string::npos, "A report can be had at any time");
    require(early.find("     4.00") != std::string::npos && early.find("500") == std::string::npos, "Settling frames are left out");

    for (int i = 0; i < 1000; ++i) require(!profile.add(5, std::nullopt, 100, 50), "A step waits for the graphics card's own times");
    while (!profile.finished()) profile.add(5, right, 100, 50);
    require(!profile.add(5, right, 100, 50), "Nothing is measured after the last");
    const std::string all = profile.report("");
    require(all.find("Stopped early") == std::string::npos, "A whole report says so");
    for (const auto& step : profile.steps()) require(all.find(step.name) != std::string::npos, "Every step is in it");
}
