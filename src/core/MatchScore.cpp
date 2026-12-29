#include "MatchScore.h"

#include <sstream>

#include "SavedSettings.h"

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

std::string MatchScore::write() const {
    std::ostringstream text;
    for (size_t i = 0; i < kLevels.size(); ++i) text << kLevels[i] << ' ' << tallies[i].won << ' ' << tallies[i].lost << '\n';
    return text.str();
}

MatchScore MatchScore::read(std::string_view text) {
    MatchScore score;
    std::istringstream lines{std::string(text)};
    std::string line;
    while (std::getline(lines, line)) {
        std::istringstream words(line);
        std::string level;
        Tally tally;
        if (!(words >> level >> tally.won >> tally.lost) || tally.won < 0 || tally.lost < 0) continue;
        if (Tally* kept = score.against(level)) *kept = tally;
    }
    return score;
}

std::filesystem::path MatchScore::file(bool packaged) {
    const std::filesystem::path settings = SavedSettings::file(packaged);
    return settings.empty() ? settings : settings.parent_path() / (packaged ? "score.txt" : "score-development.txt");
}
