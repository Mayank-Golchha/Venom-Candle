#pragma once

#include <filesystem>
#include <string_view>

namespace vc {
std::filesystem::path userDataDirectory();
std::filesystem::path userConfigPath();
std::filesystem::path userIndicatorDirectory(const std::filesystem::path& assetRoot);
std::filesystem::path indicatorTemplateDirectory();
bool validIndicatorTemplateName(std::string_view name);
bool indicatorAutoRestoreEnabled();
void setIndicatorAutoRestore(bool enabled);
}
