#include "GameFiles.h"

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
