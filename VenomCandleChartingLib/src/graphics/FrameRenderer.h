#pragma once

#include <vulkan/vulkan.h>
#include <imgui.h>

#include <cstdint>
#include <filesystem>
#include <vector>

#include "core/Config.h"

struct SDL_Window;

namespace vc {

class VulkanContext;
class Swapchain;

// Owns frame synchronisation, command buffers and the ImGui Vulkan backend.
// Chart rendering is recorded by the caller between beginChartPass() and
// endFrame().
class FrameRenderer {
public:
    FrameRenderer(VulkanContext& context,
                  Swapchain& swapchain,
                  SDL_Window* window,
                  const RenderConfig& renderConfig,
                  const UiConfig& uiConfig,
                  const std::filesystem::path& assetRoot,
                  bool initializePlatformBackend = true);
    ~FrameRenderer();

    FrameRenderer(const FrameRenderer&) = delete;
    FrameRenderer& operator=(const FrameRenderer&) = delete;

    bool beginFrame();
    void beginUiFrame();
    void activateUiContext() const noexcept;
    void beginChartPass(const Color& clearColor);
    void recordUi();
    bool endFrame();

    void onSwapchainRecreated();

    [[nodiscard]] VkCommandBuffer commandBuffer() const;
    [[nodiscard]] std::uint32_t frameIndex() const noexcept { return m_frameIndex; }
    [[nodiscard]] VkExtent2D extent() const noexcept;
    [[nodiscard]] VkDescriptorSet logoTexture() const noexcept { return m_logoDescriptor; }

private:
    struct FrameResources {
        VkCommandPool commandPool = VK_NULL_HANDLE;
        VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
        VkSemaphore imageAvailable = VK_NULL_HANDLE;
        VkFence fence = VK_NULL_HANDLE;
    };

    void createFrameResources();
    void destroyFrameResources();
    void createRenderFinishedSemaphores();
    void destroyRenderFinishedSemaphores();
    void initImGui(SDL_Window* window, const UiConfig& uiConfig, const std::filesystem::path& assetRoot,
                   bool initializePlatformBackend);
    void shutdownImGui();
    void scaleUiToPixels();
    void createLogoTexture(const std::filesystem::path& path);
    void destroyLogoTexture();

    VulkanContext* m_context = nullptr;
    Swapchain* m_swapchain = nullptr;
    std::vector<FrameResources> m_frames;
    std::vector<VkSemaphore> m_renderFinished;
    std::uint32_t m_frameIndex = 0;
    std::uint32_t m_imageIndex = 0;
    std::uint32_t m_framesInFlight = 2;
    VkFormat m_colorFormat = VK_FORMAT_UNDEFINED;
    bool m_frameActive = false;
    bool m_passActive = false;
    bool m_imguiInitialized = false;
    bool m_platformBackendInitialized = false;
    ImGuiContext* m_imguiContext = nullptr;
    VkImage m_logoImage = VK_NULL_HANDLE;
    VkDeviceMemory m_logoMemory = VK_NULL_HANDLE;
    VkImageView m_logoView = VK_NULL_HANDLE;
    VkDescriptorSet m_logoDescriptor = VK_NULL_HANDLE;
};

} // namespace vc
