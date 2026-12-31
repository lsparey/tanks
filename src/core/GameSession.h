#pragma once

#include <cstdint>
#include <filesystem>
#include <stdexcept>

#include <glm/glm.hpp>

#include "../scene/GamepadPicker.h"
#include "../scene/MacroTerrain.h"
#include "../scene/MatchState.h"
#include "../scene/OpponentAI.h"
#include "../scene/Weather.h"
#include "InputDevice.h"
#include "MatchScore.h"
#include "PauseMenu.h"

struct GLFWwindow;

// What to play: from the start menu, or the command line. These are the choices the menu opens on.
struct GameSetup {
    enum class Menu { None, Main, Setup };
    Menu menu = Menu::None;  // let the player change the rest first; Main leads to Setup
    uint32_t seed = 0;
    bool valleyTerrain = false;
    MacroTerrain::Landform landform = MacroTerrain::Landform::Mixed;
    int terrainResolution = 257;
    int refinementPasses = 0;
    Weather::Kind weather = Weather::Clear;
    bool randomWeather = true;  // any of them instead, by the seed
    Weather::Kind sky() const { return randomWeather ? Weather::bySeed(seed) : weather; }
    bool match = true;
    bool twoPlayer = false;
    OpponentAI::Difficulty difficulty = OpponentAI::kMedium;
    CombatantId firstMover = CombatantId::Player;  // with two players
};

// What outlives one map. Each game is a new Application, so that nothing is left over from the
// last, but they share a window: closing it would lose full screen and the player's attention.
struct GameSession {
    GameSetup setup;
    bool backdrop = false;       // a picture behind the menus; not for checks and measurements
    bool splashShown = false;
    bool playOn = false;  // the last game ended by asking for another
    GLFWwindow* window = nullptr;
    glm::ivec4 windowedPlace{0};
    InputDevice inputDevice = InputDevice::Keyboard;
    GamepadPicker::Owned controllers{-1, -1};  // whose is whose, with two players and two of them
    MatchScore score;
    // What to start with: the saved choices, changed by any command-line options. Later choices
    // are added to savedGraphics and written to settingsFile; an empty path saves nothing.
    PauseMenu::Graphics graphics, savedGraphics;
    std::filesystem::path settingsFile;

    GameSession() = default;
    ~GameSession();  // closes the window
    GameSession(const GameSession&) = delete;
    GameSession& operator=(const GameSession&) = delete;
};

// This seed makes no playable map. Another one will.
struct MapRefused : std::runtime_error {
    using std::runtime_error::runtime_error;
};
