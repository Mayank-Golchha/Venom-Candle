#include "tools/builtin/BuiltinTools.h"

#include <optional>

#include "tools/DrawingPrimitives.h"

namespace vc::tools {
namespace {
class TrendLineTool final : public ChartTool {
public:
    void pointerDown(ToolContext& context, const ToolPointer& pointer) override
    {
        if (!m_anchor) m_anchor = pointer.chart;
        else {
            context.drawings.add(std::make_unique<SegmentDrawing>(*m_anchor, pointer.chart,
                Color{0.63f, 0.78f, 0.95f, 1.0f}));
            m_anchor.reset();
        }
        m_preview = pointer.chart;
    }
    void pointerMove(ToolContext&, const ToolPointer& pointer) override { m_preview = pointer.chart; }
    void cancel() override { m_anchor.reset(); }
    void drawPreview(ImDrawList* dl, const Chart& chart, const ChartLayout&) const override
    {
        if (!m_anchor) return;
        const auto a = ImVec2(static_cast<float>(chart.viewport().xForIndex(m_anchor->index)),
                              static_cast<float>(chart.viewport().yForPrice(m_anchor->price)));
        const auto b = ImVec2(static_cast<float>(chart.viewport().xForIndex(m_preview.index)),
                              static_cast<float>(chart.viewport().yForPrice(m_preview.price)));
        dl->AddLine(a, b, IM_COL32(160, 200, 245, 190), 1.5f);
    }
private:
    std::optional<ToolPoint> m_anchor;
    ToolPoint m_preview;
};
}
std::unique_ptr<ChartTool> createTrendLineTool() { return std::make_unique<TrendLineTool>(); }
} // namespace vc::tools
