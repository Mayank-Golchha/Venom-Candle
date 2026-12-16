#pragma once

#include <vulkan/vulkan.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <vector>

#include "charts/Chart.h"
#include "charts/ChartLayout.h"
#include "core/Config.h"
#include "graphics/GpuBuffer.h"
#include "graphics/Pipeline.h"

namespace vc {

class VulkanContext;

// Per-instance data uploaded to the GPU. Prices are normalized to the current
// visible range on the CPU so vertical panning does not lose precision.
struct CandleInstance {
    float open = 0.0f;
    float high = 0.0f;
    float low = 0.0f;
    float close = 0.0f;
    float index = 0.0f; // base candle index (may be fractional for LOD groups)
    float padding[3] = {0.0f, 0.0f, 0.0f};
};
static_assert(sizeof(CandleInstance) == 32);

// Instanced candle renderer: one draw call for the whole visible series.
// Horizontal pan/zoom only changes push constants; the instance buffer is
// re-uploaded only when the visible range, LOD level or price scale changes.
class CandlestickRenderer {
public:
    void initialize(VulkanContext& context,
                    VkFormat colorFormat,
                    const RenderConfig& renderConfig,
                    const ChartStyle& style,
                    const std::filesystem::path& shaderDir);
    void shutdown();

    // Live color/style update — no pipeline rebuild needed.
    void updateStyle(const ChartStyle& style) noexcept;

    void prepare(const Chart& chart, const ChartLayout& layout);
    void record(VkCommandBuffer commandBuffer,
                const Chart& chart,
                const ChartLayout& layout,
                std::uint32_t frameIndex);

    [[nodiscard]] std::uint32_t lodLevel() const noexcept { return m_lodLevel; }
    [[nodiscard]] std::size_t instanceCount() const noexcept { return m_instanceCount; }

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
        float bodyWidthRatio = 0.0f;
        float wickWidthPixels = 0.0f;
        float minBodyHeightPixels = 0.0f;
        float pad = 0.0f;
        float upColor[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        float downColor[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    };
    static_assert(sizeof(PushConstants) == 80);

    void uploadIfNeeded(std::uint32_t frameIndex);

    VkDevice m_device = VK_NULL_HANDLE;
    VkPipelineLayout m_pipelineLayout = VK_NULL_HANDLE;
    GraphicsPipeline m_pipeline;
    std::vector<GpuBuffer> m_instanceBuffers;
    std::vector<std::uint64_t> m_bufferRevisions;
    std::vector<CandleInstance> m_instances;
    ChartStyle m_style;
    std::uint32_t m_maxInstances = 0;
    std::uint64_t m_revision = 0;

    std::uint64_t m_builtSeriesRevision = UINT64_MAX;
    std::size_t m_builtLevel = SIZE_MAX;
    std::size_t m_builtFirst = SIZE_MAX;
    std::size_t m_builtLast = SIZE_MAX;
    double m_builtPriceMin = 0.0;
    double m_builtPriceMax = 0.0;

    std::uint32_t m_lodLevel = 0;
    std::size_t m_instanceCount = 0;
};

} // namespace vc
