#pragma once

#include <filesystem>
#include <string>
#include <string_view>

#include "PauseMenu.h"

// The Graphics and Sound pages' choices, kept between runs in a small text file of
// "name value" lines. Anything missing or not understood keeps its default, so
// files from older and newer versions both load.
namespace SavedSettings {
// In the player's own settings folder; empty if there is none. A build folder's game
// has its own file, so trying things out while developing leaves an installed game's alone.
std::filesystem::path file(bool packaged);

std::string write(const PauseMenu::Graphics& settings);
PauseMenu::Graphics read(std::string_view text, PauseMenu::Graphics defaults);

PauseMenu::Graphics load(const std::filesystem::path& path, PauseMenu::Graphics defaults);
// False if it could not be written. The old file survives that.
bool save(const std::filesystem::path& path, const PauseMenu::Graphics& settings);

// The same for any small file of the player's: empty if there is none.
std::string loadText(const std::filesystem::path& path);
bool saveText(const std::filesystem::path& path, const std::string& text);

// Copies to `saved` only what differs between before and after, so options given on
// the command line for one run are not saved along with the player's choice.
void keepChanges(PauseMenu::Graphics& saved, const PauseMenu::Graphics& before, const PauseMenu::Graphics& after);
}
