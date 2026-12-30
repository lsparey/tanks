#pragma once

#include <filesystem>
#include <string>

// Where the folder holding shaders/ and assets/ is: beside the program in a
// packaged game (see the README's Windows section), otherwise the source tree
// it was built from. `path` starts with a slash.
std::string gameFile(const std::string& path);
// Whether it is a packaged game, which someone is playing rather than working on.
bool isPackagedGame();
// The folder the program itself is in.
std::filesystem::path programFolder();
