#include <SDL3/SDL.h>

#include <exception>
#include <filesystem>
#include <string_view>

#include "core/Application.h"
#include "core/Config.h"
#include "core/UserPaths.h"
#include "utils/Log.h"

int main(int argc, char** argv)
{
    bool engineHostMode = false;
    for (int index = 1; index < argc; ++index)
        if (std::string_view(argv[index]) == "--engine-host") engineHostMode = true;
    std::filesystem::path assetRoot;
    if (const char* basePath = SDL_GetBasePath()) {
        assetRoot = std::filesystem::path(basePath);
    }
    if (assetRoot.empty()) {
        assetRoot = std::filesystem::current_path();
    }

    std::filesystem::path configPath = vc::userConfigPath();
    if (!std::filesystem::exists(configPath)) {
        const std::filesystem::path fallback = assetRoot / "config" / "venomcandle.cfg";
        if (std::filesystem::exists(fallback)) {
            configPath = fallback;
        }
    }

    try {
        vc::AppConfig config = vc::loadConfig(configPath);
        // The server-launched chart host draws its own window controls in the
        // existing application header, so it does not need the OS title bar.
        if (engineHostMode) config.window.customTitleBar = true;
        vc::Application application(std::move(config), assetRoot);
        application.setEngineHostMode(engineHostMode);
        if (!application.initialize()) {
            return 1;
        }
        return application.run();
    } catch (const std::exception& error) {
        vc::log::error("Fatal error: %s", error.what());
        return 1;
    }
}
