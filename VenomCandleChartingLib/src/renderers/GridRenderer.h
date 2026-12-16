#pragma once

#include <vulkan/vulkan.h>

#include <cstdint>
#include <filesystem>

#include "charts/Chart.h"
#include "charts/ChartLayout.h"
#include "core/Config.h"
#include "graphics/Pipeline.h"

namespace vc {

class VulkanContext;

// Fullscreen grid + background pass. Grid positions are evaluated in the
// fragment shader from chart-space uniforms, so panning never uploads geometry.
class GridRenderer {
public:
    void initialize(VulkanContext& context,
                    VkFormat colorFormat,
                    const ChartStyle& style,
                    const std::filesystem::path& shaderDir);
    void shutdown();

    // Live color/style update — no pipeline rebuild needed.
    void updateStyle(const ChartStyle& style) noexcept;

    void record(VkCommandBuffer commandBuffer,
                const Chart& chart,
                const ChartLayout& layout,
                VkExtent2D extent);

private:
    struct PushConstants {
        float plotX = 0.0f;
        float plotY = 0.0f;
        float plotWidth = 0.0f;
        float plotHeight = 0.0f;
        float viewportWidth = 0.0f;
        float viewportHeight = 0.0f;
        float leftIndex = 0.0f;
        float pixelsPerCandle = 0.0f;
        float priceMin = 0.0f;
        float priceMax = 0.0f;
        float priceStep = 0.0f;
        float timeStep = 0.0f;
        float lineWidth = 0.0f;
        float pad0 = 0.0f;
        float pad1 = 0.0f;
        float pad2 = 0.0f;
        float background[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        float gridColor[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    };
    static_assert(sizeof(PushConstants) == 96);

    VkDevice m_device = VK_NULL_HANDLE;
    VkPipelineLayout m_pipelineLayout = VK_NULL_HANDLE;
    GraphicsPipeline m_pipeline;
    ChartStyle m_style;
};

} // namespace vc
