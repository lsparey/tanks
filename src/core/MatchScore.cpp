#include "MatchScore.h"

MatchScore::Tally* MatchScore::against(std::string_view level) {
    for (size_t i = 0; i < kLevels.size(); ++i) if (level == kLevels[i]) return &tallies[i];
    return nullptr;
}

std::string MatchScore::summary(std::string_view level) const {
    for (size_t i = 0; i < kLevels.size(); ++i)
        if (level == kLevels[i] && level == kTwoPlayer)
            return "PLAYER 1: " + std::to_string(tallies[i].won) + "    PLAYER 2: " + std::to_string(tallies[i].lost);
        else if (level == kLevels[i])
            return std::string(level) + ": " + std::to_string(tallies[i].won) + " WON, " + std::to_string(tallies[i].lost) + " LOST";
    return {};
}
