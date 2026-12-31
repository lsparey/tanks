#include "io/GameFiles.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

int main() {
    const auto folder = std::filesystem::temp_directory_path() /
        ("tanks-files-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    try {
        auto highest = [&] { return highestNumbered(folder, "screenshot_", ".png"); };
        auto add = [&](const char* name) { std::ofstream(folder / name) << "x"; };
        require(highest() == 0, "No folder yet");
        std::filesystem::create_directories(folder);
        require(highest() == 0, "Nothing in it yet");
        for (const char* name : {"screenshot_.png", "screenshot_12a.png", "screenshot_-5.png", "screenshot_0050.jpg", "tank_0060.png",
                                 "screenshot_99999999999.png"})
            add(name);
        require(highest() == 0, "Other files are not counted");
        add("screenshot_0002.png");
        add("screenshot_0007.png");
        require(highest() == 7, "After the last, not in a gap");
        add("screenshot_10000.png");
        require(highest() == 10000, "By number, not by name");
        std::filesystem::remove_all(folder);
    } catch (const std::exception& e) {
        std::filesystem::remove_all(folder);
        std::cerr << e.what() << '\n';
        return 1;
    }
}
