#include "renderers/ChartRenderer.h"

#include <imgui.h>

namespace vc {

void ChartRenderer::initialize(VulkanContext& context,
                               VkFormat colorFormat,
                               const RenderConfig& renderConfig,
                               const ChartStyle& style,
                               const std::filesystem::path& shaderDir)
{
    m_style = style;
    m_grid.initialize(context, colorFormat, style, shaderDir);
    m_candles.initialize(context, colorFormat, renderConfig, style, shaderDir);
}

void ChartRenderer::drawFootprint(const Chart& chart, const ChartLayout& layout)
{
    if (m_style.tpoEnabled) {
        m_tpo.draw(ImGui::GetBackgroundDrawList(), chart, layout);
        return;
    }
    m_footprint.draw(ImGui::GetBackgroundDrawList(), chart, layout, m_style);
}

void ChartRenderer::shutdown()
{
    m_candles.shutdown();
    m_grid.shutdown();
}

void ChartRenderer::prepare(const Chart& chart, const ChartLayout& layout)
{
    m_candles.prepare(chart, layout);
}

void ChartRenderer::record(VkCommandBuffer commandBuffer,
                           const Chart& chart,
                           const ChartLayout& layout,
                           std::uint32_t frameIndex)
{
    m_grid.record(commandBuffer, chart, layout, VkExtent2D{static_cast<std::uint32_t>(layout.width),
                                                           static_cast<std::uint32_t>(layout.height)});
    m_candles.record(commandBuffer, chart, layout, frameIndex);
}

void ChartRenderer::updateStyle(const ChartStyle& style) noexcept
{
    m_style = style;
    m_grid.updateStyle(style);
    m_candles.updateStyle(style);
}

} // namespace vc
