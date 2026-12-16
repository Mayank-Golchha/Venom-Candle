#include "graphics/Swapchain.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <limits>
#include <stdexcept>

#include "graphics/VulkanCommon.h"
#include "graphics/VulkanContext.h"

namespace vc {

Swapchain::Swapchain(VulkanContext& context, SDL_Window* window, bool vsync)
    : m_context(&context)
    , m_window(window)
    , m_vsync(vsync)
{
    if (!recreate()) {
        throw std::runtime_error("Unable to create a Vulkan swapchain for the window size");
    }
}

Swapchain::~Swapchain()
{
    destroyImageViews();
    if (m_swapchain != VK_NULL_HANDLE) {
        vkDestroySwapchainKHR(m_context->device(), m_swapchain, nullptr);
    }
}

bool Swapchain::recreate()
{
    const VkDevice device = m_context->device();
    const VkPhysicalDevice physicalDevice = m_context->physicalDevice();

    VkSurfaceCapabilitiesKHR capabilities{};
    VK_CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice, m_context->surface(), &capabilities));

    std::uint32_t formatCount = 0;
    VK_CHECK(vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice, m_context->surface(), &formatCount, nullptr));
    std::vector<VkSurfaceFormatKHR> formats(formatCount);
    VK_CHECK(vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice, m_context->surface(), &formatCount, formats.data()));

    std::uint32_t presentModeCount = 0;
    VK_CHECK(vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice, m_context->surface(), &presentModeCount, nullptr));
    std::vector<VkPresentModeKHR> presentModes(presentModeCount);
    VK_CHECK(vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice, m_context->surface(), &presentModeCount, presentModes.data()));

    const VkSurfaceFormatKHR format = chooseFormat(formats);
    const VkPresentModeKHR presentMode = choosePresentMode(presentModes);
    const VkExtent2D extent = chooseExtent(capabilities);
    if (extent.width == 0 || extent.height == 0) {
        return false;
    }

    std::uint32_t imageCount = capabilities.minImageCount + 1;
    if (capabilities.maxImageCount > 0) {
        imageCount = std::min(imageCount, capabilities.maxImageCount);
    }

    std::array<std::uint32_t, 2> familyIndices = {m_context->graphicsFamily(), m_context->presentFamily()};
    std::uint32_t familyCount = familyIndices[0] == familyIndices[1] ? 1 : 2;

    VkSwapchainCreateInfoKHR createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    createInfo.surface = m_context->surface();
    createInfo.minImageCount = imageCount;
    createInfo.imageFormat = format.format;
    createInfo.imageColorSpace = format.colorSpace;
    createInfo.imageExtent = extent;
    createInfo.imageArrayLayers = 1;
    createInfo.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    createInfo.imageSharingMode = familyCount > 1 ? VK_SHARING_MODE_CONCURRENT : VK_SHARING_MODE_EXCLUSIVE;
    createInfo.queueFamilyIndexCount = familyCount;
    createInfo.pQueueFamilyIndices = familyCount > 1 ? familyIndices.data() : nullptr;
    createInfo.preTransform = capabilities.currentTransform;
    createInfo.compositeAlpha = (capabilities.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) != 0
        ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR
        : VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    createInfo.presentMode = presentMode;
    createInfo.clipped = VK_TRUE;
    createInfo.oldSwapchain = m_swapchain;

    VkSwapchainKHR newSwapchain = VK_NULL_HANDLE;
    const VkResult result = vkCreateSwapchainKHR(device, &createInfo, nullptr, &newSwapchain);
    if (result != VK_SUCCESS) {
        if (result == VK_ERROR_OUT_OF_DATE_KHR) {
            return false;
        }
        checkVk(result, "vkCreateSwapchainKHR", __LINE__);
    }

    destroyImageViews();
    if (m_swapchain != VK_NULL_HANDLE) {
        vkDestroySwapchainKHR(device, m_swapchain, nullptr);
    }
    m_swapchain = newSwapchain;
    m_format = format.format;
    m_extent = extent;

    std::uint32_t actualImageCount = 0;
    VK_CHECK(vkGetSwapchainImagesKHR(device, m_swapchain, &actualImageCount, nullptr));
    m_images.resize(actualImageCount);
    VK_CHECK(vkGetSwapchainImagesKHR(device, m_swapchain, &actualImageCount, m_images.data()));

    m_views.resize(actualImageCount, VK_NULL_HANDLE);
    for (std::size_t i = 0; i < m_images.size(); ++i) {
        VkImageViewCreateInfo viewInfo{};
        viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        viewInfo.image = m_images[i];
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.format = m_format;
        viewInfo.components = {VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
                               VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY};
        viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        viewInfo.subresourceRange.baseMipLevel = 0;
        viewInfo.subresourceRange.levelCount = 1;
        viewInfo.subresourceRange.baseArrayLayer = 0;
        viewInfo.subresourceRange.layerCount = 1;
        VK_CHECK(vkCreateImageView(device, &viewInfo, nullptr, &m_views[i]));
    }

    return true;
}

void Swapchain::destroyImageViews()
{
    const VkDevice device = m_context->device();
    for (VkImageView view : m_views) {
        if (view != VK_NULL_HANDLE) {
            vkDestroyImageView(device, view, nullptr);
        }
    }
    m_views.clear();
    m_images.clear();
}

VkSurfaceFormatKHR Swapchain::chooseFormat(const std::vector<VkSurfaceFormatKHR>& formats) const
{
    // UNORM keeps config/ImGui colours exactly as authored. An sRGB swapchain
    // would apply gamma conversion to already-sRGB values.
    for (const VkSurfaceFormatKHR& format : formats) {
        if (format.format == VK_FORMAT_B8G8R8A8_UNORM || format.format == VK_FORMAT_R8G8B8A8_UNORM) {
            if (format.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
                return format;
            }
        }
    }
    for (const VkSurfaceFormatKHR& format : formats) {
        if (format.format == VK_FORMAT_B8G8R8A8_UNORM || format.format == VK_FORMAT_R8G8B8A8_UNORM) {
            return format;
        }
    }
    if (!formats.empty()) {
        return formats.front();
    }
    throw std::runtime_error("The surface exposes no formats");
}

VkPresentModeKHR Swapchain::choosePresentMode(const std::vector<VkPresentModeKHR>& modes) const
{
    if (m_vsync) {
        return VK_PRESENT_MODE_FIFO_KHR;
    }
    for (VkPresentModeKHR mode : modes) {
        if (mode == VK_PRESENT_MODE_MAILBOX_KHR) {
            return mode;
        }
    }
    for (VkPresentModeKHR mode : modes) {
        if (mode == VK_PRESENT_MODE_IMMEDIATE_KHR) {
            return mode;
        }
    }
    return VK_PRESENT_MODE_FIFO_KHR;
}

VkExtent2D Swapchain::chooseExtent(const VkSurfaceCapabilitiesKHR& capabilities) const
{
    if (capabilities.currentExtent.width != std::numeric_limits<std::uint32_t>::max()) {
        return capabilities.currentExtent;
    }

    int width = 0;
    int height = 0;
    SDL_GetWindowSizeInPixels(m_window, &width, &height);

    VkExtent2D extent;
    extent.width = std::clamp(static_cast<std::uint32_t>(width),
                              capabilities.minImageExtent.width,
                              capabilities.maxImageExtent.width);
    extent.height = std::clamp(static_cast<std::uint32_t>(height),
                               capabilities.minImageExtent.height,
                               capabilities.maxImageExtent.height);
    return extent;
}

VkResult Swapchain::acquire(VkSemaphore semaphore, std::uint32_t& imageIndex) const
{
    return vkAcquireNextImageKHR(m_context->device(), m_swapchain, UINT64_MAX, semaphore, VK_NULL_HANDLE, &imageIndex);
}

} // namespace vc
