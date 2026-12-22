#include "renderers/candles/CandlestickRenderer.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

#include "graphics/VulkanCommon.h"
#include "graphics/VulkanContext.h"

namespace vc {

void CandlestickRenderer::initialize(VulkanContext& context,
                                     VkFormat colorFormat,
                                     const RenderConfig& renderConfig,
                                     const ChartStyle& style,
                                     const std::filesystem::path& shaderDir)
{
    m_device = context.device();
    m_style = style;
    m_maxInstances = std::max(renderConfig.maxCandleInstances, 256u);
    m_instances.reserve(m_maxInstances);

    VkPushConstantRange range{};
    range.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    range.offset = 0;
    range.size = sizeof(PushConstants);

    VkPipelineLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges = &range;
    VK_CHECK(vkCreatePipelineLayout(m_device, &layoutInfo, nullptr, &m_pipelineLayout));

    ShaderModule vertex = ShaderModule::load(m_device, shaderDir / "candles" / "candles.vert.spv");
    ShaderModule fragment = ShaderModule::load(m_device, shaderDir / "candles" / "candles.frag.spv");

    const VkVertexInputBindingDescription binding{
        0, sizeof(CandleInstance), VK_VERTEX_INPUT_RATE_INSTANCE};
    const VkVertexInputAttributeDescription attributes[2] = {
        {0, 0, VK_FORMAT_R32G32B32A32_SFLOAT, static_cast<std::uint32_t>(offsetof(CandleInstance, open))},
        {1, 0, VK_FORMAT_R32_SFLOAT, static_cast<std::uint32_t>(offsetof(CandleInstance, index))},
    };

    GraphicsPipelineDesc desc;
    desc.layout = m_pipelineLayout;
    desc.vertexShader = vertex.handle();
    desc.fragmentShader = fragment.handle();
    desc.bindings = &binding;
    desc.bindingCount = 1;
    desc.attributes = attributes;
    desc.attributeCount = 2;
    desc.colorFormat = colorFormat;
    desc.enableBlend = true;
    m_pipeline = GraphicsPipeline::create(m_device, desc);

    const std::uint32_t frameCount = std::max(renderConfig.framesInFlight, 1u);
    m_instanceBuffers.resize(frameCount);
    m_bufferRevisions.assign(frameCount, UINT64_MAX);
    const VkDeviceSize bufferSize = static_cast<VkDeviceSize>(m_maxInstances) * sizeof(CandleInstance);
    for (GpuBuffer& buffer : m_instanceBuffers) {
        buffer.create(m_device,
                      context.physicalDevice(),
                      bufferSize,
                      VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    }
}

void CandlestickRenderer::shutdown()
{
    m_instanceBuffers.clear();
    m_bufferRevisions.clear();
    m_instances.clear();
    m_pipeline = GraphicsPipeline{};
    if (m_device != VK_NULL_HANDLE && m_pipelineLayout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(m_device, m_pipelineLayout, nullptr);
    }
    m_pipelineLayout = VK_NULL_HANDLE;
    m_device = VK_NULL_HANDLE;
}

void CandlestickRenderer::prepare(const Chart& chart, const ChartLayout& layout)
{
    const ChartViewport& viewport = chart.viewport();
    const CandleSeries& series = chart.series();

    if (m_style.footprintEnabled || m_style.clusterEnabled || m_style.tpoEnabled) {
        if (!m_instances.empty()) {
            m_instances.clear();
            ++m_revision;
        }
        m_instanceCount = 0;
        m_builtSeriesRevision = series.revision();
        m_builtLevel = UINT32_MAX;
        m_builtFirst = m_builtLast = SIZE_MAX;
        return;
    }

    m_lodLevel = static_cast<std::uint32_t>(
        series.lodLevelForPixelsPerCandle(viewport.pixelsPerCandle(), chart.config().view.lodMinPixelsPerCandle));

    const std::size_t group = CandleSeries::lodGroupSize(m_lodLevel);
    const auto [firstBase, lastBase] = viewport.visibleBaseRange(series.size());
    const std::vector<Candle>& candles = series.lodCandles(m_lodLevel);

    if (candles.empty() || layout.plot.empty()) {
        if (!m_instances.empty()) {
            m_instances.clear();
            m_instanceCount = 0;
            ++m_revision;
        }
        m_builtSeriesRevision = series.revision();
        m_builtLevel = m_lodLevel;
        m_builtFirst = SIZE_MAX;
        m_builtLast = SIZE_MAX;
        return;
    }

    std::size_t first = firstBase / group;
    std::size_t last = lastBase / group;
    first = std::min(first, candles.size() - 1);
    last = std::min(last, candles.size() - 1);
    if (last < first) {
        last = first;
    }

    const double priceMin = viewport.priceMin();
    const double priceMax = viewport.priceMax();
    const double priceRange = std::max(priceMax - priceMin, 1e-12);

    const bool unchanged = m_builtSeriesRevision == series.revision()
        && m_builtLevel == m_lodLevel
        && m_builtFirst == first
        && m_builtLast == last
        && m_builtPriceMin == priceMin
        && m_builtPriceMax == priceMax;
    if (unchanged) {
        return;
    }

    const std::size_t available = last - first + 1;
    const std::size_t count = std::min<std::size_t>(available, m_maxInstances);
    m_instances.clear();
    m_instances.reserve(count);

    // The shader adds +0.5 to centre each candle within its time slot.
    // For LOD level N, each slot spans `group` base candles. The base index of
    // the slot's left edge is `lodIndex * group`; the per-LOD half-offset
    // `(group-1)*0.5` moves the index to the geometric centre of the slot so
    // that after the shader adds its own +0.5 the total offset equals +group/2.
    const double lodHalfOffset = static_cast<double>(group - 1) * 0.5;
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t lodIndex = first + i;
        const Candle& candle = candles[lodIndex];
        CandleInstance instance;
        instance.open  = static_cast<float>((candle.open  - priceMin) / priceRange);
        instance.high  = static_cast<float>((candle.high  - priceMin) / priceRange);
        instance.low   = static_cast<float>((candle.low   - priceMin) / priceRange);
        instance.close = static_cast<float>((candle.close - priceMin) / priceRange);
        // base-space left edge of this LOD slot + half-slot offset.
        // The vertex shader adds another +0.5 to reach the pixel centre.
        instance.index = static_cast<float>(static_cast<double>(lodIndex * group) + lodHalfOffset);
        m_instances.push_back(instance);
    }

    m_instanceCount = m_instances.size();
    m_builtSeriesRevision = series.revision();
    m_builtLevel = m_lodLevel;
    m_builtFirst = first;
    m_builtLast = last;
    m_builtPriceMin = priceMin;
    m_builtPriceMax = priceMax;
    ++m_revision;
}

void CandlestickRenderer::uploadIfNeeded(std::uint32_t frameIndex)
{
    if (m_instances.empty() || m_instanceBuffers.empty()) {
        return;
    }

    const std::size_t index = frameIndex % m_instanceBuffers.size();
    if (m_bufferRevisions[index] == m_revision) {
        return;
    }

    GpuBuffer& buffer = m_instanceBuffers[index];
    const std::size_t bytes = m_instances.size() * sizeof(CandleInstance);
    if (bytes > buffer.size()) {
        throw std::runtime_error("Candle instance buffer overflow");
    }
    std::memcpy(buffer.mapped(), m_instances.data(), bytes);
    m_bufferRevisions[index] = m_revision;
}

void CandlestickRenderer::record(VkCommandBuffer commandBuffer,
                                 const Chart& chart,
                                 const ChartLayout& layout,
                                 std::uint32_t frameIndex)
{
    if (m_instances.empty()) {
        return;
    }

    uploadIfNeeded(frameIndex);

    const std::size_t bufferIndex = frameIndex % m_instanceBuffers.size();
    const ChartViewport& viewport = chart.viewport();

    PushConstants push;
    push.plotX = static_cast<float>(layout.plot.x);
    push.plotY = static_cast<float>(layout.plot.y);
    push.plotWidth = static_cast<float>(layout.plot.w);
    push.plotHeight = static_cast<float>(layout.plot.h);
    push.viewportWidth = static_cast<float>(layout.width);
    push.viewportHeight = static_cast<float>(layout.height);
    push.leftIndex = static_cast<float>(viewport.leftIndex());
    push.pixelsPerCandle = static_cast<float>(viewport.pixelsPerCandle());
    push.bodyWidthRatio = m_style.bodyWidthRatio;
    push.wickWidthPixels = m_style.wickWidthPixels;
    push.minBodyHeightPixels = m_style.minBodyHeightPixels;
    push.upColor[0] = m_style.bullish.r;
    push.upColor[1] = m_style.bullish.g;
    push.upColor[2] = m_style.bullish.b;
    push.upColor[3] = m_style.bullish.a;
    push.downColor[0] = m_style.bearish.r;
    push.downColor[1] = m_style.bearish.g;
    push.downColor[2] = m_style.bearish.b;
    push.downColor[3] = m_style.bearish.a;

    vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipeline.handle());
    vkCmdPushConstants(commandBuffer,
                       m_pipelineLayout,
                       VK_SHADER_STAGE_VERTEX_BIT,
                       0,
                       sizeof(push),
                       &push);

    VkDeviceSize offset = 0;
    const VkBuffer buffer = m_instanceBuffers[bufferIndex].handle();
    vkCmdBindVertexBuffers(commandBuffer, 0, 1, &buffer, &offset);

    const int scissorX = static_cast<int>(std::floor(layout.plot.x));
    const int scissorY = static_cast<int>(std::floor(layout.plot.y));
    const int scissorW = static_cast<int>(std::ceil(layout.plot.w));
    const int scissorH = static_cast<int>(std::ceil(layout.plot.h));
    if (scissorW > 0 && scissorH > 0) {
        VkRect2D scissor{};
        scissor.offset = {scissorX, scissorY};
        scissor.extent = {static_cast<std::uint32_t>(scissorW), static_cast<std::uint32_t>(scissorH)};
        vkCmdSetScissor(commandBuffer, 0, 1, &scissor);
    }

    vkCmdDraw(commandBuffer, 12, static_cast<std::uint32_t>(m_instances.size()), 0, 0);
}

void CandlestickRenderer::updateStyle(const ChartStyle& style) noexcept
{
    m_style = style;
    // Push constants are rebuilt every record() call, so just updating m_style
    // is enough — the new colors will appear on the very next frame.
}

} // namespace vc
