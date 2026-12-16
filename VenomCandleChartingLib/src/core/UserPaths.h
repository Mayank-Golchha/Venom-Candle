#pragma once

#include <filesystem>

namespace vc {
std::filesystem::path userDataDirectory();
std::filesystem::path userConfigPath();
std::filesystem::path userIndicatorDirectory(const std::filesystem::path& assetRoot);
}
