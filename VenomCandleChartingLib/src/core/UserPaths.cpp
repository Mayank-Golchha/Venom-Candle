#include "UserPaths.h"
#include <SDL3/SDL.h>
#include <string>

namespace vc {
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
