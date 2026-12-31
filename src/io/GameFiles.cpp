#include "GameFiles.h"

#include <algorithm>
#include <charconv>
#include <filesystem>
#include <system_error>

#ifdef _WIN32
#include <windows.h>
#endif

std::filesystem::path programFolder() {
#ifdef _WIN32
    std::wstring name(32768, L'\0');  // the longest path Windows can return
    name.resize(GetModuleFileNameW(nullptr, name.data(), static_cast<DWORD>(name.size())));
    return std::filesystem::path(name).parent_path();
#else
    std::error_code error;
    return std::filesystem::read_symlink("/proc/self/exe", error).parent_path();
#endif
}

namespace {

// Empty unless the game's files are beside the program.
std::string packageRoot() {
    const std::filesystem::path beside = programFolder();
    std::error_code error;
    if (!beside.empty() && std::filesystem::exists(beside / "shaders" / "basic.vert.spv", error) &&
        std::filesystem::exists(beside / "assets" / "models", error))
        return beside.string();
    return {};
}

}  // namespace

bool isPackagedGame() {
    static const bool packaged = !packageRoot().empty();
    return packaged;
}

std::string gameFile(const std::string& path) {
    static const std::string root = isPackagedGame() ? packageRoot() : ASSET_ROOT;
    return root + path;
}

int highestNumbered(const std::filesystem::path& folder, std::string_view start, std::string_view end) {
    int highest = 0;
    std::error_code error;
    std::filesystem::directory_iterator file(folder, error);
    for (; !error && file != std::filesystem::directory_iterator(); file.increment(error)) {
        const auto wide = file->path().filename().u8string();  // string() may throw on Windows
        const std::string name(wide.begin(), wide.end());
        if (name.size() <= start.size() + end.size() || !name.starts_with(start) || !name.ends_with(end)) continue;
        const char* const last = name.data() + name.size() - end.size();
        int number = 0;
        const auto read = std::from_chars(name.data() + start.size(), last, number);
        if (read.ec == std::errc{} && read.ptr == last) highest = std::max(highest, number);
    }
    return highest;
}
