#include "renderers/GridRenderer.h"

#include <algorithm>

#include "charts/AxisTicks.h"
#include "graphics/VulkanCommon.h"
#include "graphics/VulkanContext.h"

namespace vc {

void GridRenderer::initialize(VulkanContext& context,
                              VkFormat colorFormat,
                              const ChartStyle& style,
                              const std::filesystem::path& shaderDir)
{
    m_device = context.device();
    m_style = style;

    VkPushConstantRange range{};
    range.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    range.offset = 0;
    range.size = sizeof(PushConstants);

    VkPipelineLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges = &range;
    VK_CHECK(vkCreatePipelineLayout(m_device, &layoutInfo, nullptr, &m_pipelineLayout));

    ShaderModule vertex = ShaderModule::load(m_device, shaderDir / "grid" / "grid.vert.spv");
    ShaderModule fragment = ShaderModule::load(m_device, shaderDir / "grid" / "grid.frag.spv");

    GraphicsPipelineDesc desc;
    desc.layout = m_pipelineLayout;
    desc.vertexShader = vertex.handle();
    desc.fragmentShader = fragment.handle();
    desc.colorFormat = colorFormat;
    desc.enableBlend = false;
    m_pipeline = GraphicsPipeline::create(m_device, desc);
}

void GridRenderer::shutdown()
{
    m_pipeline = GraphicsPipeline{};
    if (m_device != VK_NULL_HANDLE && m_pipelineLayout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(m_device, m_pipelineLayout, nullptr);
    }
    m_pipelineLayout = VK_NULL_HANDLE;
    m_device = VK_NULL_HANDLE;
}

void GridRenderer::record(VkCommandBuffer commandBuffer,
                          const Chart& chart,
                          const ChartLayout& layout,
                          VkExtent2D extent)
{
    const ChartViewport& viewport = chart.viewport();
    const CandleSeries& series = chart.series();

    const PriceTicks priceTicks = computePriceTicks(viewport.priceMin(),
                                                    viewport.priceMax(),
                                                    layout.plot.h,
                                                    m_style.minPriceLabelSpacing);
    const TimeTicks timeTicks = computeTimeTicks(series,
                                                 viewport.leftIndex(),
                                                 viewport.pixelsPerCandle(),
                                                 layout.plot.w,
                                                 m_style.minTimeLabelSpacing);

    PushConstants push;
    push.plotX = static_cast<float>(layout.plot.x);
    push.plotY = static_cast<float>(layout.plot.y);
    push.plotWidth = static_cast<float>(layout.plot.w);
    push.plotHeight = static_cast<float>(layout.plot.h);
    push.viewportWidth = static_cast<float>(extent.width);
    push.viewportHeight = static_cast<float>(extent.height);
    push.leftIndex = static_cast<float>(viewport.leftIndex());
    push.pixelsPerCandle = static_cast<float>(viewport.pixelsPerCandle());
    push.priceMin = static_cast<float>(viewport.priceMin());
    push.priceMax = static_cast<float>(viewport.priceMax());
    push.priceStep = static_cast<float>(priceTicks.step);
    push.timeStep = static_cast<float>(timeTicks.stepCandles);
    push.lineWidth = m_style.gridLineWidthPixels;
    push.background[0] = m_style.background.r;
    push.background[1] = m_style.background.g;
    push.background[2] = m_style.background.b;
    push.background[3] = m_style.background.a;
    push.gridColor[0] = m_style.grid.r;
    push.gridColor[1] = m_style.grid.g;
    push.gridColor[2] = m_style.grid.b;
    push.gridColor[3] = m_style.grid.a;

    VkRect2D scissor{};
    scissor.offset = {static_cast<std::int32_t>(std::max(0.0, std::floor(layout.bounds.x))),
                      static_cast<std::int32_t>(std::max(0.0, std::floor(layout.bounds.y)))};
    const auto right = std::min<double>(extent.width, std::ceil(layout.bounds.right()));
    const auto bottom = std::min<double>(extent.height, std::ceil(layout.bounds.bottom()));
    scissor.extent = {static_cast<std::uint32_t>(std::max(0.0, right - scissor.offset.x)),
                      static_cast<std::uint32_t>(std::max(0.0, bottom - scissor.offset.y))};

    vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipeline.handle());
    vkCmdPushConstants(commandBuffer,
                       m_pipelineLayout,
                       VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                       0,
                       sizeof(push),
                       &push);
    vkCmdSetScissor(commandBuffer, 0, 1, &scissor);
    vkCmdDraw(commandBuffer, 3, 1, 0, 0);
}

void GridRenderer::updateStyle(const ChartStyle& style) noexcept
{
    m_style = style;
}

} // namespace vc
