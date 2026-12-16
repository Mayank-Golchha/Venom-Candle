#pragma once

#include <vulkan/vulkan.h>

#include <cstdint>
#include <vector>

struct SDL_Window;

namespace vc {

// Owns the Vulkan instance, surface, physical/logical device and queues.
// Swapchain and frame resources are handled by their own RAII classes.
class VulkanContext {
public:
    VulkanContext(SDL_Window* window, bool enableValidation);
    ~VulkanContext();

    VulkanContext(const VulkanContext&) = delete;
    VulkanContext& operator=(const VulkanContext&) = delete;
    VulkanContext(VulkanContext&&) = delete;
    VulkanContext& operator=(VulkanContext&&) = delete;

    [[nodiscard]] VkInstance instance() const noexcept { return m_instance; }
    [[nodiscard]] VkSurfaceKHR surface() const noexcept { return m_surface; }
    [[nodiscard]] VkPhysicalDevice physicalDevice() const noexcept { return m_physicalDevice; }
    [[nodiscard]] VkDevice device() const noexcept { return m_device; }
    [[nodiscard]] VkQueue graphicsQueue() const noexcept { return m_graphicsQueue; }
    [[nodiscard]] VkQueue presentQueue() const noexcept { return m_presentQueue; }
    [[nodiscard]] std::uint32_t graphicsFamily() const noexcept { return m_graphicsFamily; }
    [[nodiscard]] std::uint32_t presentFamily() const noexcept { return m_presentFamily; }
    [[nodiscard]] const VkPhysicalDeviceProperties& properties() const noexcept { return m_properties; }

    [[nodiscard]] std::uint32_t apiVersion() const noexcept { return m_apiVersion; }

private:
    void createInstance(bool enableValidation);
    void createSurface(SDL_Window* window);
    void pickPhysicalDevice();
    void createDevice();
    void createDebugMessenger();
    [[nodiscard]] bool hasValidationLayer() const;

    VkInstance m_instance = VK_NULL_HANDLE;
    VkSurfaceKHR m_surface = VK_NULL_HANDLE;
    VkPhysicalDevice m_physicalDevice = VK_NULL_HANDLE;
    VkDevice m_device = VK_NULL_HANDLE;
    VkQueue m_graphicsQueue = VK_NULL_HANDLE;
    VkQueue m_presentQueue = VK_NULL_HANDLE;
    std::uint32_t m_graphicsFamily = 0;
    std::uint32_t m_presentFamily = 0;
    VkPhysicalDeviceProperties m_properties{};
    VkDebugUtilsMessengerEXT m_debugMessenger = VK_NULL_HANDLE;
    PFN_vkDestroyDebugUtilsMessengerEXT m_destroyDebugMessenger = nullptr;
    std::uint32_t m_apiVersion = VK_API_VERSION_1_3;
};

} // namespace vc
