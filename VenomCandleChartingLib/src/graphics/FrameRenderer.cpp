#include "graphics/FrameRenderer.h"

#include <SDL3/SDL.h>

#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_vulkan.h>
#include <png.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>

#include "graphics/Swapchain.h"
#include "graphics/VulkanCommon.h"
#include "graphics/VulkanContext.h"
#include "utils/Log.h"

namespace vc {
namespace {

constexpr std::uint32_t kImGuiImageCount = 8;

std::uint32_t findMemoryType(VkPhysicalDevice physical, std::uint32_t bits,
                             VkMemoryPropertyFlags properties)
{
    VkPhysicalDeviceMemoryProperties memory{};
    vkGetPhysicalDeviceMemoryProperties(physical, &memory);
    for (std::uint32_t i = 0; i < memory.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (memory.memoryTypes[i].propertyFlags & properties) == properties) return i;
    throw std::runtime_error("No Vulkan memory type for application logo");
}

void imageBarrier(VkCommandBuffer commandBuffer,
                  VkImage image,
                  VkImageLayout oldLayout,
                  VkImageLayout newLayout,
                  VkPipelineStageFlags2 srcStage,
                  VkAccessFlags2 srcAccess,
                  VkPipelineStageFlags2 dstStage,
                  VkAccessFlags2 dstAccess)
{
    VkImageMemoryBarrier2 barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    barrier.srcStageMask = srcStage;
    barrier.srcAccessMask = srcAccess;
    barrier.dstStageMask = dstStage;
    barrier.dstAccessMask = dstAccess;
    barrier.oldLayout = oldLayout;
    barrier.newLayout = newLayout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.baseMipLevel = 0;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.baseArrayLayer = 0;
    barrier.subresourceRange.layerCount = 1;

    VkDependencyInfo dependency{};
    dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dependency.imageMemoryBarrierCount = 1;
    dependency.pImageMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(commandBuffer, &dependency);
}

} // namespace

FrameRenderer::FrameRenderer(VulkanContext& context,
                             Swapchain& swapchain,
                             SDL_Window* window,
                             const RenderConfig& renderConfig,
                             const UiConfig& uiConfig,
                             const std::filesystem::path& assetRoot,
                             bool initializePlatformBackend)
    : m_context(&context)
    , m_swapchain(&swapchain)
    , m_framesInFlight(std::max(renderConfig.framesInFlight, 1u))
    , m_colorFormat(swapchain.format())
{
    createFrameResources();
    createRenderFinishedSemaphores();
    initImGui(window, uiConfig, assetRoot, initializePlatformBackend);
}

FrameRenderer::~FrameRenderer()
{
    if (m_context != nullptr && m_context->device() != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(m_context->device());
    }
    shutdownImGui();
    destroyRenderFinishedSemaphores();
    destroyFrameResources();
}

void FrameRenderer::createFrameResources()
{
    const VkDevice device = m_context->device();
    m_frames.resize(m_framesInFlight);

    for (FrameResources& frame : m_frames) {
        VkCommandPoolCreateInfo poolInfo{};
        poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        poolInfo.queueFamilyIndex = m_context->graphicsFamily();
        VK_CHECK(vkCreateCommandPool(device, &poolInfo, nullptr, &frame.commandPool));

        VkCommandBufferAllocateInfo allocateInfo{};
        allocateInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        allocateInfo.commandPool = frame.commandPool;
        allocateInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocateInfo.commandBufferCount = 1;
        VK_CHECK(vkAllocateCommandBuffers(device, &allocateInfo, &frame.commandBuffer));

        VkSemaphoreCreateInfo semaphoreInfo{};
        semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        VK_CHECK(vkCreateSemaphore(device, &semaphoreInfo, nullptr, &frame.imageAvailable));

        VkFenceCreateInfo fenceInfo{};
        fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        VK_CHECK(vkCreateFence(device, &fenceInfo, nullptr, &frame.fence));
    }
}

void FrameRenderer::destroyFrameResources()
{
    const VkDevice device = m_context->device();
    for (FrameResources& frame : m_frames) {
        if (frame.fence != VK_NULL_HANDLE) {
            vkDestroyFence(device, frame.fence, nullptr);
        }
        if (frame.imageAvailable != VK_NULL_HANDLE) {
            vkDestroySemaphore(device, frame.imageAvailable, nullptr);
        }
        if (frame.commandPool != VK_NULL_HANDLE) {
            vkDestroyCommandPool(device, frame.commandPool, nullptr);
        }
    }
    m_frames.clear();
}

void FrameRenderer::createRenderFinishedSemaphores()
{
    destroyRenderFinishedSemaphores();
    m_renderFinished.resize(m_swapchain->imageCount(), VK_NULL_HANDLE);
    VkSemaphoreCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    for (VkSemaphore& semaphore : m_renderFinished) {
        VK_CHECK(vkCreateSemaphore(m_context->device(), &info, nullptr, &semaphore));
    }
}

void FrameRenderer::destroyRenderFinishedSemaphores()
{
    for (VkSemaphore semaphore : m_renderFinished) {
        if (semaphore != VK_NULL_HANDLE) {
            vkDestroySemaphore(m_context->device(), semaphore, nullptr);
        }
    }
    m_renderFinished.clear();
}

void FrameRenderer::initImGui(SDL_Window* window, const UiConfig& uiConfig,
                              const std::filesystem::path& assetRoot,
                              bool initializePlatformBackend)
{
    IMGUI_CHECKVERSION();
    ImGuiContext* previousContext = ImGui::GetCurrentContext();
    m_imguiContext = ImGui::CreateContext();
    // CreateContext restores the previous context when one exists. Explicitly
    // select this renderer's context before configuring IO or initializing
    // either backend, otherwise a second window attaches to the main window.
    ImGui::SetCurrentContext(m_imguiContext);

    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    ImGui::StyleColorsDark();

    ImGuiStyle& style = ImGui::GetStyle();
    style.Colors[ImGuiCol_WindowBg] = ImVec4(0.0f, 0.0f, 0.0f, 1.0f);
    style.Colors[ImGuiCol_ChildBg]  = ImVec4(0.0f, 0.0f, 0.0f, 1.0f); // optional, for child/scroll regions

    style.WindowRounding = 4.0f;
    style.FrameRounding = 3.0f;
    style.GrabRounding = 3.0f;

    bool fontLoaded = false;
    if (!uiConfig.fontPath.empty()) {
        std::filesystem::path fontPath(uiConfig.fontPath);
        if (fontPath.is_relative()) {
            fontPath = assetRoot / fontPath;
        }
        if (std::filesystem::exists(fontPath)) {
            fontLoaded = io.Fonts->AddFontFromFileTTF(fontPath.string().c_str(), uiConfig.fontSize) != nullptr;
        }
    }
    if (!fontLoaded) {
        io.Fonts->AddFontDefault();
    }

    if (initializePlatformBackend) {
        if (!ImGui_ImplSDL3_InitForVulkan(window)) {
            ImGui::DestroyContext(m_imguiContext);
            m_imguiContext = nullptr;
            if (previousContext) ImGui::SetCurrentContext(previousContext);
            throw std::runtime_error(std::string("ImGui_ImplSDL3_InitForVulkan failed: ") + SDL_GetError());
        }
        m_platformBackendInitialized = true;
    }

    ImGui_ImplVulkan_InitInfo info{};
    info.ApiVersion = m_context->apiVersion();
    info.Instance = m_context->instance();
    info.PhysicalDevice = m_context->physicalDevice();
    info.Device = m_context->device();
    info.QueueFamily = m_context->graphicsFamily();
    info.Queue = m_context->graphicsQueue();
    info.DescriptorPoolSize = 64;
    info.MinImageCount = kImGuiImageCount;
    info.ImageCount = kImGuiImageCount;
    info.PipelineInfoMain.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
    info.PipelineInfoMain.PipelineRenderingCreateInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    info.PipelineInfoMain.PipelineRenderingCreateInfo.colorAttachmentCount = 1;
    info.PipelineInfoMain.PipelineRenderingCreateInfo.pColorAttachmentFormats = &m_colorFormat;
    info.UseDynamicRendering = true;
    info.CheckVkResultFn = nullptr;

    if (!ImGui_ImplVulkan_Init(&info)) {
        if (m_platformBackendInitialized) ImGui_ImplSDL3_Shutdown();
        m_platformBackendInitialized = false;
        ImGui::DestroyContext(m_imguiContext);
        m_imguiContext = nullptr;
        if (previousContext) ImGui::SetCurrentContext(previousContext);
        throw std::runtime_error("ImGui_ImplVulkan_Init failed");
    }

    m_imguiInitialized = true;
    createLogoTexture(assetRoot / "assets" / "appImages" / "venom-candle-64.png");
    if (previousContext && previousContext != m_imguiContext)
        ImGui::SetCurrentContext(previousContext);
}

void FrameRenderer::createLogoTexture(const std::filesystem::path& path)
{
    png_image png{};
    png.version = PNG_IMAGE_VERSION;
    if (!png_image_begin_read_from_file(&png, path.string().c_str())) {
        log::warn("Could not load app logo: %s", path.string().c_str());
        return;
    }
    png.format = PNG_FORMAT_RGBA;
    std::vector<png_byte> pixels(PNG_IMAGE_SIZE(png));
    if (!png_image_finish_read(&png, nullptr, pixels.data(), 0, nullptr)) {
        png_image_free(&png);
        log::warn("Could not decode app logo: %s", path.string().c_str());
        return;
    }
    const VkDevice device = m_context->device();
    const VkDeviceSize byteCount = pixels.size();
    VkBuffer staging = VK_NULL_HANDLE;
    VkDeviceMemory stagingMemory = VK_NULL_HANDLE;
    VkBufferCreateInfo bufferInfo{};
    bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size = byteCount;
    bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VK_CHECK(vkCreateBuffer(device, &bufferInfo, nullptr, &staging));
    VkMemoryRequirements bufferReq{};
    vkGetBufferMemoryRequirements(device, staging, &bufferReq);
    VkMemoryAllocateInfo allocation{};
    allocation.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocation.allocationSize = bufferReq.size;
    allocation.memoryTypeIndex = findMemoryType(m_context->physicalDevice(), bufferReq.memoryTypeBits,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    VK_CHECK(vkAllocateMemory(device, &allocation, nullptr, &stagingMemory));
    VK_CHECK(vkBindBufferMemory(device, staging, stagingMemory, 0));
    void* mapped = nullptr;
    VK_CHECK(vkMapMemory(device, stagingMemory, 0, byteCount, 0, &mapped));
    std::memcpy(mapped, pixels.data(), pixels.size());
    vkUnmapMemory(device, stagingMemory);

    VkImageCreateInfo imageInfo{};
    imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.format = VK_FORMAT_R8G8B8A8_UNORM;
    imageInfo.extent = {png.width, png.height, 1};
    imageInfo.mipLevels = 1;
    imageInfo.arrayLayers = 1;
    imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VK_CHECK(vkCreateImage(device, &imageInfo, nullptr, &m_logoImage));
    VkMemoryRequirements imageReq{};
    vkGetImageMemoryRequirements(device, m_logoImage, &imageReq);
    allocation.allocationSize = imageReq.size;
    allocation.memoryTypeIndex = findMemoryType(m_context->physicalDevice(), imageReq.memoryTypeBits,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VK_CHECK(vkAllocateMemory(device, &allocation, nullptr, &m_logoMemory));
    VK_CHECK(vkBindImageMemory(device, m_logoImage, m_logoMemory, 0));

    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    poolInfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    poolInfo.queueFamilyIndex = m_context->graphicsFamily();
    VK_CHECK(vkCreateCommandPool(device, &poolInfo, nullptr, &pool));
    VkCommandBuffer command = VK_NULL_HANDLE;
    VkCommandBufferAllocateInfo commandInfo{};
    commandInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    commandInfo.commandPool = pool;
    commandInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    commandInfo.commandBufferCount = 1;
    VK_CHECK(vkAllocateCommandBuffers(device, &commandInfo, &command));
    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VK_CHECK(vkBeginCommandBuffer(command, &begin));
    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = m_logoImage;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
        0, 0, nullptr, 0, nullptr, 1, &barrier);
    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {png.width, png.height, 1};
    vkCmdCopyBufferToImage(command, staging, m_logoImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        0, 0, nullptr, 0, nullptr, 1, &barrier);
    VK_CHECK(vkEndCommandBuffer(command));
    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &command;
    VK_CHECK(vkQueueSubmit(m_context->graphicsQueue(), 1, &submit, VK_NULL_HANDLE));
    VK_CHECK(vkQueueWaitIdle(m_context->graphicsQueue()));
    vkDestroyCommandPool(device, pool, nullptr);
    vkDestroyBuffer(device, staging, nullptr);
    vkFreeMemory(device, stagingMemory, nullptr);

    VkImageViewCreateInfo viewInfo{};
    viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    viewInfo.image = m_logoImage;
    viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format = VK_FORMAT_R8G8B8A8_UNORM;
    viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VK_CHECK(vkCreateImageView(device, &viewInfo, nullptr, &m_logoView));
    m_logoDescriptor = ImGui_ImplVulkan_AddTexture(m_logoView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    png_image_free(&png);
}

void FrameRenderer::destroyLogoTexture()
{
    if (!m_context) return;
    if (m_logoDescriptor) ImGui_ImplVulkan_RemoveTexture(m_logoDescriptor);
    m_logoDescriptor = VK_NULL_HANDLE;
    if (m_logoView) vkDestroyImageView(m_context->device(), m_logoView, nullptr);
    if (m_logoImage) vkDestroyImage(m_context->device(), m_logoImage, nullptr);
    if (m_logoMemory) vkFreeMemory(m_context->device(), m_logoMemory, nullptr);
    m_logoView = VK_NULL_HANDLE;
    m_logoImage = VK_NULL_HANDLE;
    m_logoMemory = VK_NULL_HANDLE;
}

void FrameRenderer::shutdownImGui()
{
    if (!m_imguiInitialized) {
        return;
    }
    ImGuiContext* previous = ImGui::GetCurrentContext();
    ImGuiContext* destroyed = m_imguiContext;
    activateUiContext();
    destroyLogoTexture();
    ImGui_ImplVulkan_Shutdown();
    if (m_platformBackendInitialized) ImGui_ImplSDL3_Shutdown();
    m_platformBackendInitialized = false;
    ImGui::DestroyContext(destroyed);
    m_imguiContext = nullptr;
    if (previous && previous != destroyed) ImGui::SetCurrentContext(previous);
    m_imguiInitialized = false;
}

void FrameRenderer::onSwapchainRecreated()
{
    activateUiContext();
    m_colorFormat = m_swapchain->format();
    createRenderFinishedSemaphores();

    if (!m_imguiInitialized) {
        return;
    }

    ImGui_ImplVulkan_PipelineInfo info{};
    info.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
    info.PipelineRenderingCreateInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    info.PipelineRenderingCreateInfo.colorAttachmentCount = 1;
    info.PipelineRenderingCreateInfo.pColorAttachmentFormats = &m_colorFormat;
    ImGui_ImplVulkan_CreateMainPipeline(&info);
}

bool FrameRenderer::beginFrame()
{
    FrameResources& frame = m_frames[m_frameIndex];
    VK_CHECK(vkWaitForFences(m_context->device(), 1, &frame.fence, VK_TRUE, UINT64_MAX));

    const VkResult acquireResult = m_swapchain->acquire(frame.imageAvailable, m_imageIndex);
    if (acquireResult == VK_ERROR_OUT_OF_DATE_KHR) {
        return false;
    }
    if (acquireResult != VK_SUCCESS && acquireResult != VK_SUBOPTIMAL_KHR) {
        checkVk(acquireResult, "vkAcquireNextImageKHR", __LINE__);
    }

    VK_CHECK(vkResetFences(m_context->device(), 1, &frame.fence));
    VK_CHECK(vkResetCommandBuffer(frame.commandBuffer, 0));

    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VK_CHECK(vkBeginCommandBuffer(frame.commandBuffer, &beginInfo));

    m_frameActive = true;
    return true;
}

void FrameRenderer::beginUiFrame()
{
    activateUiContext();
    ImGui_ImplVulkan_NewFrame();
    if (m_platformBackendInitialized) ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    scaleUiToPixels();
}

void FrameRenderer::activateUiContext() const noexcept
{
    if (m_imguiContext) ImGui::SetCurrentContext(m_imguiContext);
}

void FrameRenderer::scaleUiToPixels()
{
    ImGuiIO& io = ImGui::GetIO();
    const float scaleX = io.DisplayFramebufferScale.x;
    const float scaleY = io.DisplayFramebufferScale.y;
    if (!(scaleX > 0.0f) || !(scaleY > 0.0f)) {
        return;
    }
    if (std::abs(scaleX - 1.0f) < 1e-4f && std::abs(scaleY - 1.0f) < 1e-4f) {
        return;
    }

    io.DisplaySize = ImVec2(io.DisplaySize.x * scaleX, io.DisplaySize.y * scaleY);
    io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
    if (io.MousePos.x > -FLT_MAX) {
        io.MousePos.x *= scaleX;
    }
    if (io.MousePos.y > -FLT_MAX) {
        io.MousePos.y *= scaleY;
    }
}

void FrameRenderer::beginChartPass(const Color& clearColor)
{
    const VkCommandBuffer commandBuffer = m_frames[m_frameIndex].commandBuffer;
    const VkImage image = m_swapchain->image(m_imageIndex);

    imageBarrier(commandBuffer,
                 image,
                 VK_IMAGE_LAYOUT_UNDEFINED,
                 VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                 VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,
                 0,
                 VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                 VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);

    VkRenderingAttachmentInfo colorAttachment{};
    colorAttachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    colorAttachment.imageView = m_swapchain->imageView(m_imageIndex);
    colorAttachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    colorAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    colorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    colorAttachment.clearValue.color = {{clearColor.r, clearColor.g, clearColor.b, clearColor.a}};

    const VkExtent2D extent = m_swapchain->extent();
    VkRenderingInfo renderingInfo{};
    renderingInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    renderingInfo.renderArea = {{0, 0}, extent};
    renderingInfo.layerCount = 1;
    renderingInfo.colorAttachmentCount = 1;
    renderingInfo.pColorAttachments = &colorAttachment;

    vkCmdBeginRendering(commandBuffer, &renderingInfo);

    VkViewport viewport{};
    viewport.x = 0.0f;
    viewport.y = 0.0f;
    viewport.width = static_cast<float>(extent.width);
    viewport.height = static_cast<float>(extent.height);
    viewport.minDepth = 0.0f;
    viewport.maxDepth = 1.0f;
    vkCmdSetViewport(commandBuffer, 0, 1, &viewport);

    VkRect2D scissor{};
    scissor.offset = {0, 0};
    scissor.extent = extent;
    vkCmdSetScissor(commandBuffer, 0, 1, &scissor);

    m_passActive = true;
}

void FrameRenderer::recordUi()
{
    activateUiContext();
    ImGui::Render();
    ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), m_frames[m_frameIndex].commandBuffer);
}

bool FrameRenderer::endFrame()
{
    const VkCommandBuffer commandBuffer = m_frames[m_frameIndex].commandBuffer;

    if (m_passActive) {
        vkCmdEndRendering(commandBuffer);
        m_passActive = false;

        imageBarrier(commandBuffer,
                     m_swapchain->image(m_imageIndex),
                     VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                     VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                     VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                     VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT,
                     0);
    }

    VK_CHECK(vkEndCommandBuffer(commandBuffer));

    const VkSemaphore waitSemaphore = m_frames[m_frameIndex].imageAvailable;
    const VkSemaphore signalSemaphore = m_renderFinished[m_imageIndex];
    constexpr VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;

    VkSubmitInfo submitInfo{};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.waitSemaphoreCount = 1;
    submitInfo.pWaitSemaphores = &waitSemaphore;
    submitInfo.pWaitDstStageMask = &waitStage;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &commandBuffer;
    submitInfo.signalSemaphoreCount = 1;
    submitInfo.pSignalSemaphores = &signalSemaphore;

    VK_CHECK(vkQueueSubmit(m_context->graphicsQueue(), 1, &submitInfo, m_frames[m_frameIndex].fence));

    VkPresentInfoKHR presentInfo{};
    presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    presentInfo.waitSemaphoreCount = 1;
    presentInfo.pWaitSemaphores = &signalSemaphore;
    presentInfo.swapchainCount = 1;
    const VkSwapchainKHR swapchain = m_swapchain->handle();
    presentInfo.pSwapchains = &swapchain;
    presentInfo.pImageIndices = &m_imageIndex;

    const VkResult presentResult = vkQueuePresentKHR(m_context->presentQueue(), &presentInfo);

    m_frameActive = false;
    m_frameIndex = (m_frameIndex + 1) % m_framesInFlight;

    return presentResult == VK_ERROR_OUT_OF_DATE_KHR || presentResult == VK_SUBOPTIMAL_KHR;
}

VkCommandBuffer FrameRenderer::commandBuffer() const
{
    return m_frames[m_frameIndex].commandBuffer;
}

VkExtent2D FrameRenderer::extent() const noexcept
{
    return m_swapchain->extent();
}

} // namespace vc
