#pragma once

#include <vulkan/vulkan.h>

#include <stdexcept>
#include <string>

namespace vc {

inline void checkVk(VkResult result, const char* expression, int line)
{
    if (result != VK_SUCCESS) {
        throw std::runtime_error(std::string("Vulkan call failed: ") + expression
                                 + " (VkResult " + std::to_string(static_cast<int>(result))
                                 + ", line " + std::to_string(line) + ")");
    }
}

} // namespace vc

#define VK_CHECK(expression) ::vc::checkVk((expression), #expression, __LINE__)
