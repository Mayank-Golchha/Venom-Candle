#include "UserPaths.h"
#include <SDL3/SDL.h>
#include <string>
#include <cctype>
#include <fstream>
#include <cstdint>
#include <sstream>

namespace vc {
std::filesystem::path indicatorTemplateDirectory()
{
    const char* base = SDL_GetBasePath();
    const auto root = base ? std::filesystem::u8path(base) : std::filesystem::current_path();
    // Keep accounts sharing an installation separate without storing personal paths.
    char* preferencePath = SDL_GetPrefPath("VenomCandle", "VenomCandle");
    std::uint64_t userKey = 14695981039346656037ull;
    if (preferencePath) {
        for (const unsigned char* p = reinterpret_cast<const unsigned char*>(preferencePath); *p; ++p) {
            userKey ^= *p;
            userKey *= 1099511628211ull;
        }
        SDL_free(preferencePath);
    }
    std::ostringstream key;
    key << std::hex << userKey;
    return root / "user-data" / key.str() / "indicator-templates";
}

bool validIndicatorTemplateName(std::string_view name)
{
    if (name.empty() || name.size() > 64 || name == "last-session") return false;
    for (unsigned char c : name) if (!std::isalnum(c) && c != '-' && c != '_' && c != ' ') return false;
    return true;
}

bool indicatorAutoRestoreEnabled()
{
    std::error_code ec;
    return !std::filesystem::exists(indicatorTemplateDirectory() / "auto-restore.disabled", ec);
}

void setIndicatorAutoRestore(bool enabled)
{
    std::error_code ec;
    const auto dir = indicatorTemplateDirectory();
    std::filesystem::create_directories(dir, ec);
    if (enabled) std::filesystem::remove(dir / "auto-restore.disabled", ec);
    else std::ofstream(dir / "auto-restore.disabled").put('1');
}
std::filesystem::path userDataDirectory()
{
    if (const char* overridePath = SDL_getenv("VENOMCANDLE_DATA_DIR");
        overridePath != nullptr && *overridePath != '\0') {
        const auto path = std::filesystem::u8path(overridePath);
        std::error_code error;
        std::filesystem::create_directories(path, error);
        return path;
    }
    char* path = SDL_GetPrefPath("VenomCandle", "VenomCandle");
    if (path == nullptr) return std::filesystem::current_path() / "VenomCandle";
    const std::string utf8(path);
    SDL_free(path);
    return std::filesystem::u8path(utf8);
}

std::filesystem::path userConfigPath()
{
    return userDataDirectory() / "config" / "venomcandle.cfg";
}

std::filesystem::path userIndicatorDirectory(const std::filesystem::path& assetRoot)
{
    const auto target = userDataDirectory() / "config" / "indicators";
    std::error_code error;
    std::filesystem::create_directories(target, error);
    error.clear();
    const auto defaults = assetRoot / "config" / "indicators";
    if (std::filesystem::is_directory(defaults, error)) {
        error.clear();
        std::filesystem::copy(defaults, target,
            std::filesystem::copy_options::recursive | std::filesystem::copy_options::skip_existing,
            error);
    }
    return target;
}
}
