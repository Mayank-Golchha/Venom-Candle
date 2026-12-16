#pragma once

#include <vulkan/vulkan.h>

#include <cstdint>
#include <vector>

struct SDL_Window;

namespace vc {

class VulkanContext;

// Owns the swapchain images and views. Recreation keeps the old swapchain
// alive until the replacement has been created.
class Swapchain {
public:
    Swapchain(VulkanContext& context, SDL_Window* window, bool vsync);
    ~Swapchain();

    Swapchain(const Swapchain&) = delete;
    Swapchain& operator=(const Swapchain&) = delete;

    bool recreate();

    [[nodiscard]] VkSwapchainKHR handle() const noexcept { return m_swapchain; }
    [[nodiscard]] VkFormat format() const noexcept { return m_format; }
    [[nodiscard]] VkExtent2D extent() const noexcept { return m_extent; }
    [[nodiscard]] std::uint32_t imageCount() const noexcept { return static_cast<std::uint32_t>(m_images.size()); }
    [[nodiscard]] VkImage image(std::uint32_t index) const { return m_images.at(index); }
    [[nodiscard]] VkImageView imageView(std::uint32_t index) const { return m_views.at(index); }

    [[nodiscard]] VkResult acquire(VkSemaphore semaphore, std::uint32_t& imageIndex) const;

private:
    void destroyImageViews();
    [[nodiscard]] VkSurfaceFormatKHR chooseFormat(const std::vector<VkSurfaceFormatKHR>& formats) const;
    [[nodiscard]] VkPresentModeKHR choosePresentMode(const std::vector<VkPresentModeKHR>& modes) const;
    [[nodiscard]] VkExtent2D chooseExtent(const VkSurfaceCapabilitiesKHR& capabilities) const;

    VulkanContext* m_context = nullptr;
    SDL_Window* m_window = nullptr;
    bool m_vsync = true;

    VkSwapchainKHR m_swapchain = VK_NULL_HANDLE;
    VkFormat m_format = VK_FORMAT_UNDEFINED;
    VkExtent2D m_extent{};
    std::vector<VkImage> m_images;
    std::vector<VkImageView> m_views;
};

} // namespace vc
