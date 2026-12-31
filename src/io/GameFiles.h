#pragma once

#include <filesystem>
#include <string>
#include <string_view>

// Where the folder holding shaders/ and assets/ is: beside the program in a
// packaged game (see the README's Windows section), otherwise the source tree
// it was built from. `path` starts with a slash.
std::string gameFile(const std::string& path);
// Whether it is a packaged game, which someone is playing rather than working on.
bool isPackagedGame();
// The highest number among the files in `folder` named `start`, digits, `end`. 0 for none, or no such folder.
int highestNumbered(const std::filesystem::path& folder, std::string_view start, std::string_view end);
// The folder the program itself is in.
std::filesystem::path programFolder();
