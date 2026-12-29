#pragma once

#include <array>
#include <filesystem>
#include <string>
#include <string_view>

// Matches won and lost against each difficulty level, kept between runs in a file like
// the settings' (see SavedSettings). Only finished matches count.
struct MatchScore {
    struct Tally { int won = 0, lost = 0; };
    static constexpr std::array<const char*, 3> kLevels{"EASY", "MEDIUM", "HARD"};
    std::array<Tally, 3> tallies{};

    // Null for a level that is not one of the three.
    Tally* against(std::string_view level);
    // "MEDIUM: 4 WON, 2 LOST"; empty for a level that is not one of the three.
    std::string summary(std::string_view level) const;

    std::string write() const;
    static MatchScore read(std::string_view text);
    static std::filesystem::path file(bool packaged);
};
