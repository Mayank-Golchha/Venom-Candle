#include "tools/builtin/BuiltinTools.h"

#include <cmath>
#include <optional>

#include "tools/DrawingPrimitives.h"

namespace vc::tools {
namespace {
class DatePriceRangeTool final : public ChartTool {
public:
    void pointerDown(ToolContext&, const ToolPointer& p) override { m_anchor = p.chart; m_preview = p.chart; m_dragging = true; }
    void pointerMove(ToolContext&, const ToolPointer& p) override { if (m_dragging) m_preview = p.chart; }
    void pointerUp(ToolContext& context, const ToolPointer& p) override
    {
        if (!m_dragging || !m_anchor) return;
        m_preview = p.chart;
        if (std::abs(m_preview.index - m_anchor->index) > 0.5 || std::abs(m_preview.price - m_anchor->price) > 1e-9)
            context.drawings.add(std::make_unique<RangeDrawing>(*m_anchor, m_preview, Color{0.55f, 0.72f, 0.92f, 1.0f}));
        m_anchor.reset(); m_dragging = false;
    }
    void cancel() override { m_anchor.reset(); m_dragging = false; }
    void drawPreview(ImDrawList* dl, const Chart& chart, const ChartLayout& layout) const override
    {
        if (m_anchor) RangeDrawing(*m_anchor, m_preview, Color{0.55f, 0.72f, 0.92f, 1.0f}).draw(dl, chart, layout);
    }
private:
    std::optional<ToolPoint> m_anchor;
    ToolPoint m_preview;
    bool m_dragging = false;
};
}
std::unique_ptr<ChartTool> createDatePriceRangeTool() { return std::make_unique<DatePriceRangeTool>(); }
} // namespace vc::tools
