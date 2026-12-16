#include "tools/builtin/BuiltinTools.h"

#include <optional>
#include <cmath>
#include <cstdio>

#include "tools/DrawingPrimitives.h"

namespace vc::tools {
namespace {
enum class Variant { Ray, Extended, Vertical, HorizontalRay, Cross, Info, Angle };
class VariantTool final : public ChartTool {
public:
    explicit VariantTool(Variant variant) : m_variant(variant) {}
    void pointerDown(ToolContext& context, const ToolPointer& p) override
    {
        if (m_variant == Variant::Vertical) { context.drawings.add(std::make_unique<VerticalDrawing>(p.chart.index, m_color)); return; }
        if (m_variant == Variant::HorizontalRay) { context.drawings.add(std::make_unique<HorizontalDrawing>(p.chart.price, m_color, true, p.chart.index)); return; }
        if (m_variant == Variant::Cross) {
            context.drawings.add(std::make_unique<HorizontalDrawing>(p.chart.price, m_color));
            context.drawings.add(std::make_unique<VerticalDrawing>(p.chart.index, m_color)); return;
        }
        if (!m_anchor) m_anchor = p.chart;
        else {
            std::string label;
            char text[96];
            if (m_variant == Variant::Info) {
                std::snprintf(text, sizeof(text), "Δ %.3f  |  %.1f bars", p.chart.price - m_anchor->price, p.chart.index - m_anchor->index);
                label = text;
            } else if (m_variant == Variant::Angle) {
                const ImVec2 a{static_cast<float>(context.chart.viewport().xForIndex(m_anchor->index)), static_cast<float>(context.chart.viewport().yForPrice(m_anchor->price))};
                const double degrees = std::atan2(static_cast<double>(a.y - p.screen.y), static_cast<double>(p.screen.x - a.x)) * 180.0 / 3.141592653589793;
                std::snprintf(text, sizeof(text), "%.1f°", degrees);
                label = text;
            }
            const auto mode = m_variant == Variant::Ray ? SegmentMode::Ray :
                m_variant == Variant::Extended ? SegmentMode::Extended : SegmentMode::Segment;
            context.drawings.add(std::make_unique<SegmentDrawing>(*m_anchor, p.chart, m_color, label, mode));
            m_anchor.reset();
        }
    }
    void pointerMove(ToolContext&, const ToolPointer& p) override { m_preview = p.chart; }
    void cancel() override { m_anchor.reset(); }
    void drawPreview(ImDrawList* dl, const Chart& chart, const ChartLayout& layout) const override
    { if (m_anchor) SegmentDrawing(*m_anchor, m_preview, m_color, {},
        m_variant == Variant::Ray ? SegmentMode::Ray : m_variant == Variant::Extended ? SegmentMode::Extended : SegmentMode::Segment).draw(dl, chart, layout); }
private:
    Variant m_variant;
    Color m_color{0.45f, 0.7f, 0.95f, 1.0f};
    std::optional<ToolPoint> m_anchor;
    ToolPoint m_preview{};
};
}
std::unique_ptr<ChartTool> createRayTool() { return std::make_unique<VariantTool>(Variant::Ray); }
std::unique_ptr<ChartTool> createExtendedLineTool() { return std::make_unique<VariantTool>(Variant::Extended); }
std::unique_ptr<ChartTool> createVerticalLineTool() { return std::make_unique<VariantTool>(Variant::Vertical); }
std::unique_ptr<ChartTool> createHorizontalRayTool() { return std::make_unique<VariantTool>(Variant::HorizontalRay); }
std::unique_ptr<ChartTool> createCrossLineTool() { return std::make_unique<VariantTool>(Variant::Cross); }
std::unique_ptr<ChartTool> createInfoLineTool() { return std::make_unique<VariantTool>(Variant::Info); }
std::unique_ptr<ChartTool> createTrendAngleTool() { return std::make_unique<VariantTool>(Variant::Angle); }
} // namespace vc::tools
