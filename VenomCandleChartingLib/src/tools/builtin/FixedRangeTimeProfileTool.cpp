#include "tools/builtin/BuiltinTools.h"

#include <algorithm>
#include <cmath>

#include "tools/DrawingPrimitives.h"
#include "tools/builtin/TwoPointGesture.h"
#include "indicators/builtin/overlay/MarketProfile.h"

namespace vc::tools {
namespace {
class FixedRangeTimeProfileTool final : public ChartTool {
public:
    void pointerDown(ToolContext& context, const ToolPointer& p) override
    { ToolPoint end; if (m_gesture.press(p, end)) commit(context, end); }
    void pointerMove(ToolContext&, const ToolPointer& p) override { m_gesture.move(p); }
    void pointerUp(ToolContext& context, const ToolPointer& p) override
    { ToolPoint end; if (m_gesture.release(p, end)) commit(context, end); }
    void cancel() override { m_gesture.reset(); }
    void drawPreview(ImDrawList* dl, const Chart& chart, const ChartLayout& layout) const override
    {
        if (m_gesture.active())
            RangeDrawing(m_gesture.anchor(), m_gesture.preview(), {0.36f, 0.54f, 0.72f, 1.0f}).draw(dl, chart, layout);
    }
private:
    void commit(ToolContext& context, ToolPoint end)
    {
        const ToolPoint start = m_gesture.anchor();
        m_gesture.reset();
        if (std::abs(start.index - end.index) < 1e-9 || context.chart.series().empty()) return;
        const MarketProfile* profile = nullptr;
        for (const auto& overlay : context.chart.overlays()) {
            profile = dynamic_cast<const MarketProfile*>(overlay.get());
            if (profile) break;
        }
        MarketProfile fallback({}, false);
        if (!profile) profile = &fallback;
        const auto last = static_cast<long long>(context.chart.series().size() - 1);
        const auto lo = static_cast<std::size_t>(std::clamp(std::llround(std::min(start.index, end.index)), 0LL, last));
        const auto hi = static_cast<std::size_t>(std::clamp(std::llround(std::max(start.index, end.index)), 0LL, last));
        auto data = profile->buildFixedRange(context.chart.series(), context.chart.footprintView(), lo, hi);
        context.drawings.add(std::make_unique<FixedRangeTimeProfileDrawing>(
            start, end, context.chart.series(), std::move(data), *profile));
    }
    TwoPointGesture m_gesture;
};
}
std::unique_ptr<ChartTool> createFixedRangeTimeProfileTool()
{ return std::make_unique<FixedRangeTimeProfileTool>(); }
} // namespace vc::tools
