#include "SavedSettings.h"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <sstream>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace SavedSettings {
namespace {

using PauseMenu::Graphics;

struct Switch { const char* name; bool Graphics::*value; };
constexpr Switch kSwitches[] = {
    {"full-screen", &Graphics::fullScreen},
    {"shadows", &Graphics::shadows},
    {"ambient-occlusion", &Graphics::ambientOcclusion},
    {"full-tree-detail", &Graphics::fullTreeDetail},
    {"reflections", &Graphics::reflections},
    {"anti-aliasing", &Graphics::antiAliasing},
    {"glow", &Graphics::glow},
    {"sound", &Graphics::sound},
};
struct Level { const char* name; int Graphics::*value; int most; };
constexpr Level kLevels[] = {
    {"tree-shadow-maps", &Graphics::treeShadowMode, 1},
    {"bounced-light", &Graphics::bouncedLight, 2},
    {"ray-quality", &Graphics::rayQuality, 2},
    {"dlss", &Graphics::dlss, 6},
    {"fsr", &Graphics::fsr, 5},
    {"master-volume", &Graphics::masterVolume, 100},
    {"engine-volume", &Graphics::engineVolume, 100},
    {"effects-volume", &Graphics::effectsVolume, 100},
    {"vibration", &Graphics::vibration, 100},
};
constexpr const char* kResolution = "render-resolution";  // percent

std::filesystem::path settingsFolder() {
#ifdef _WIN32
    wchar_t folder[32768];
    const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", folder, static_cast<DWORD>(std::size(folder)));
    if (length > 0 && length < std::size(folder)) return std::filesystem::path(folder) / "Tanks";
#else
    if (const char* folder = std::getenv("XDG_CONFIG_HOME"); folder && *folder == '/')
        return std::filesystem::path(folder) / "tanks";
    if (const char* home = std::getenv("HOME"); home && *home) return std::filesystem::path(home) / ".config" / "tanks";
#endif
    return {};
}

}  // namespace

std::filesystem::path file(bool packaged) {
    const std::filesystem::path folder = settingsFolder();
    return folder.empty() ? folder : folder / (packaged ? "settings.txt" : "settings-development.txt");
}

std::string write(const Graphics& settings) {
    std::ostringstream text;
    for (const Switch& s : kSwitches) text << s.name << ' ' << (settings.*s.value ? 1 : 0) << '\n';
    for (const Level& l : kLevels) text << l.name << ' ' << settings.*l.value << '\n';
    text << kResolution << ' ' << int(settings.renderScale * 100 + .5f) << '\n';
    return text.str();
}

Graphics read(std::string_view text, Graphics settings) {
    std::istringstream lines{std::string(text)};
    std::string line;
    while (std::getline(lines, line)) {
        std::istringstream words(line);
        std::string name, extra;
        int value = 0;
        if (!(words >> name >> value) || words >> extra) continue;
        for (const Switch& s : kSwitches)
            if (name == s.name && (value == 0 || value == 1)) settings.*s.value = value == 1;
        for (const Level& l : kLevels)
            if (name == l.name && value >= 0 && value <= l.most) settings.*l.value = value;
        if (name == kResolution && value >= 25 && value <= 100) settings.renderScale = float(value) / 100;
    }
    return settings;
}

std::string loadText(const std::filesystem::path& path) {
    std::ifstream in(path);
    if (!in) return {};
    std::string text(4096, '\0');  // far more than we write
    in.read(text.data(), std::streamsize(text.size()));
    text.resize(size_t(in.gcount()));
    return text;
}

bool saveText(const std::filesystem::path& path, const std::string& text) {
    if (path.empty()) return false;
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    if (error) return false;
    // Written beside it and moved into place, so stopping halfway cannot spoil it.
    std::filesystem::path unfinished = path;
    unfinished += ".new";
    {
        std::ofstream out(unfinished, std::ios::trunc);
        out << text;
        out.close();
        if (!out) return false;
    }
    std::filesystem::rename(unfinished, path, error);
    return !error;
}

Graphics load(const std::filesystem::path& path, Graphics defaults) { return read(loadText(path), defaults); }
bool save(const std::filesystem::path& path, const Graphics& settings) { return saveText(path, write(settings)); }

void keepChanges(Graphics& saved, const Graphics& before, const Graphics& after) {
    for (const Switch& s : kSwitches) if (before.*s.value != after.*s.value) saved.*s.value = after.*s.value;
    for (const Level& l : kLevels) if (before.*l.value != after.*l.value) saved.*l.value = after.*l.value;
    if (before.renderScale != after.renderScale) saved.renderScale = after.renderScale;
}

}
