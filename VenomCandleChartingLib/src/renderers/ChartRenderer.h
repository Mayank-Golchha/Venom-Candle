#pragma once

#include <vulkan/vulkan.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>

#include "charts/Chart.h"
#include "charts/ChartLayout.h"
#include "core/Config.h"
#include "renderers/GridRenderer.h"
#include "renderers/candles/CandlestickRenderer.h"
#include "renderers/footprint/FootprintRenderer.h"
#include "renderers/tpo/TpoRenderer.h"

namespace vc {

class VulkanContext;

// Orchestrates chart render passes. Future visualisations (footprint, volume,
// renko, ...) plug in here next to the candlestick renderer.
class ChartRenderer {
public:
    void initialize(VulkanContext& context,
                    VkFormat colorFormat,
                    const RenderConfig& renderConfig,
                    const ChartStyle& style,
                    const std::filesystem::path& shaderDir);
    void shutdown();

    // Propagates a style change to all sub-renderers. No pipeline rebuild.
    void updateStyle(const ChartStyle& style) noexcept;

    void prepare(const Chart& chart, const ChartLayout& layout);
    void record(VkCommandBuffer commandBuffer,
                const Chart& chart,
                const ChartLayout& layout,
                std::uint32_t frameIndex);
    void drawFootprint(const Chart& chart, const ChartLayout& layout);

    [[nodiscard]] std::uint32_t lodLevel() const noexcept { return m_candles.lodLevel(); }
    [[nodiscard]] std::size_t instanceCount() const noexcept { return m_candles.instanceCount(); }

private:
    GridRenderer m_grid;
    CandlestickRenderer m_candles;
    FootprintRenderer m_footprint;
    TpoRenderer m_tpo;
    ChartStyle m_style;
};

} // namespace vc
