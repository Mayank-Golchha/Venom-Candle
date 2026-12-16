#include "tools/builtin/BuiltinTools.h"

#include <cmath>
#include "tools/DrawingPrimitives.h"
#include "tools/builtin/TwoPointGesture.h"

namespace vc::tools {
namespace {
class VolumeProfileTool final : public ChartTool {
public:
    void pointerDown(ToolContext& context, const ToolPointer& p) override
    { ToolPoint end; if (m_gesture.press(p, end)) commit(context, end); }
    void pointerMove(ToolContext&, const ToolPointer& p) override { m_gesture.move(p); }
    void pointerUp(ToolContext& context, const ToolPointer& p) override
    { ToolPoint end; if (m_gesture.release(p, end)) commit(context, end); }
    void cancel() override { m_gesture.reset(); }
    void drawPreview(ImDrawList* dl, const Chart& chart, const ChartLayout&) const override
    {
        if (!m_gesture.active()) return;
        const auto screen = [&chart](const ToolPoint& point) {
            return ImVec2{static_cast<float>(chart.viewport().xForIndex(point.index)),
                          static_cast<float>(chart.viewport().yForPrice(point.price))};
        };
        const ImVec2 anchor = screen(m_gesture.anchor());
        const ImVec2 preview = screen(m_gesture.preview());
        const ImVec2 min{std::min(anchor.x, preview.x), std::min(anchor.y, preview.y)};
        const ImVec2 max{std::max(anchor.x, preview.x), std::max(anchor.y, preview.y)};
        constexpr ImU32 gold = IM_COL32(218, 180, 66, 245);
        dl->AddRect(min, max, gold, 0.0f, 0, 1.5f);
        for (const ImVec2 point : {anchor, preview}) {
            dl->AddCircleFilled(point, 4.5f, IM_COL32(18, 19, 22, 255));
            dl->AddCircleFilled(point, 3.0f, gold);
        }
    }
private:
    void commit(ToolContext& context, ToolPoint end)
    {
        const ToolPoint start = m_gesture.anchor();
        m_gesture.reset();
        if (std::abs(start.index - end.index) < 1e-9 || context.chart.series().empty()) return;
        if (auto* engine = context.chart.marketDataEngine()) {
            const auto& series = context.chart.series();
            const auto hi = static_cast<std::size_t>(std::clamp(std::llround(std::max(start.index, end.index)),
                0LL, static_cast<long long>(series.size() - 1)));
            const auto lo = static_cast<std::size_t>(std::clamp(std::llround(std::min(start.index, end.index)),
                0LL, static_cast<long long>(series.size() - 1)));
            const TimestampNs rangeStart = series[lo].openTime;
            const TimestampNs rangeEnd = hi + 1 < series.size()
                ? series[hi + 1].openTime
                : series[hi].openTime + context.chart.config().timeframe.nanoseconds();
            PriceLevelAggregate aggregate(engine->tickSize());
            if (engine->tryQueryCachedPriceLevels(rangeStart, rangeEnd, aggregate) && aggregate.size() > 0) {
                context.drawings.add(std::make_unique<VolumeProfileDrawing>(start, end, aggregate, &series));
                return;
            }
        }
        // OHLC approximation remains available for historical candle-only charts
        // or while raw edge blocks are still being prefetched.
        context.drawings.add(std::make_unique<VolumeProfileDrawing>(start, end, context.chart.series()));
    }
    TwoPointGesture m_gesture;
};
}
std::unique_ptr<ChartTool> createVolumeProfileTool() { return std::make_unique<VolumeProfileTool>(); }
} // namespace vc::tools
