#include "core/MatchScore.h"
#include "core/SavedSettings.h"

#include <chrono>
#include <cmath>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool ok, const char* what) { if (!ok) throw std::runtime_error(what); }
using PauseMenu::Graphics;
bool same(const Graphics& a, const Graphics& b) { return SavedSettings::write(a) == SavedSettings::write(b); }
}

int main() {
    try {
        Graphics opposite;
        opposite.fullScreen = true;
        opposite.shadows = false;
        opposite.treeShadowMode = 0;
        opposite.bouncedLight = 2;
        opposite.rayQuality = 0;
        opposite.renderScale = .67f;
        opposite.ambientOcclusion = false;
        opposite.fullTreeDetail = true;
        opposite.reflections = false;
        opposite.antiAliasing = false;
        opposite.glow = false;
        opposite.sound = false;

        // Every row comes back, from either set of defaults.
        for (const Graphics& wanted : {Graphics{}, opposite}) {
            for (const Graphics& defaults : {Graphics{}, opposite}) {
                const Graphics g = SavedSettings::read(SavedSettings::write(wanted), defaults);
                require(g.fullScreen == wanted.fullScreen && g.shadows == wanted.shadows &&
                        g.treeShadowMode == wanted.treeShadowMode && g.bouncedLight == wanted.bouncedLight &&
                        g.rayQuality == wanted.rayQuality && std::abs(g.renderScale - wanted.renderScale) < 1e-4f &&
                        g.ambientOcclusion == wanted.ambientOcclusion && g.fullTreeDetail == wanted.fullTreeDetail &&
                        g.reflections == wanted.reflections && g.antiAliasing == wanted.antiAliasing &&
                        g.glow == wanted.glow && g.sound == wanted.sound, "Every setting survives being saved");
            }
        }

        require(same(SavedSettings::read("", opposite), opposite), "Nothing saved keeps the defaults");
        require(same(SavedSettings::read("nonsense\nglow\nglow yes\nglow 0 1\nshadows 7\nbounced-light 3\nray-quality -1\n"
                                         "render-resolution 5\nrender-resolution 900\nfuture-setting 1\n\n", {}), {}),
                "What is not understood is ignored");
        require(!SavedSettings::read("future-setting 1\r\nglow 0\r\n", {}).glow, "Good lines beside unknown ones still count");

        // Started with bounced light for one run; only the glow was chosen.
        Graphics saved, before, after;
        before.bouncedLight = after.bouncedLight = 1;
        after.glow = false;
        SavedSettings::keepChanges(saved, before, after);
        require(!saved.glow && saved.bouncedLight == 0, "Only what was changed is saved");
        Graphics all;
        SavedSettings::keepChanges(all, Graphics{}, opposite);
        require(same(all, opposite), "Every setting can be changed");

        const auto folder = std::filesystem::temp_directory_path() /
            ("tanks-settings-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        const auto path = folder / "inner" / "settings.txt";
        require(same(SavedSettings::load(path, opposite), opposite), "No file keeps the defaults");
        require(SavedSettings::save(path, Graphics{}) && SavedSettings::save(path, opposite), "Saves, and saves again");
        require(same(SavedSettings::load(path, {}), opposite), "Loads what was saved last");
        require(!SavedSettings::save(path / "below-a-file.txt", {}) && !SavedSettings::save({}, {}), "Says when it cannot save");

        MatchScore score;
        score.against("MEDIUM")->won = 4;
        score.against("MEDIUM")->lost = 2;
        score.against("HARD")->lost = 1;
        require(score.summary("MEDIUM") == "MEDIUM: 4 WON, 2 LOST", "The score reads plainly");
        score.against(MatchScore::kTwoPlayer)->lost = 3;
        require(score.summary(MatchScore::kTwoPlayer) == "PLAYER 1: 0    PLAYER 2: 3", "Two players have their own score");
        require(!score.against("") && score.summary("").empty(), "An unnamed level keeps no score");
        const auto scoreFile = folder / "score.txt";
        require(SavedSettings::saveText(scoreFile, score.write()), "The score saves");
        const MatchScore loaded = MatchScore::read(SavedSettings::loadText(scoreFile));
        require(loaded.write() == score.write(), "And loads");
        require(MatchScore::read("MEDIUM 3\nHARD -1 2\nnonsense\nEASY 1 2\r\n").write() == "EASY 1 2\nMEDIUM 0 0\nHARD 0 0\nTWO-PLAYER 0 0\n",
                "Damaged lines count for nothing");
        require(MatchScore::file(true) != SavedSettings::file(true) || MatchScore::file(true).empty(), "It has its own file");

        std::filesystem::remove_all(folder);
        require(SavedSettings::file(true) != SavedSettings::file(false) || SavedSettings::file(true).empty(),
                "A build folder's settings are kept apart");
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
