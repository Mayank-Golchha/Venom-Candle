#include "tools/builtin/BuiltinTools.h"

#include <memory>

#include "tools/DrawingPrimitives.h"

namespace vc::tools {
namespace {
class LongShortPositionTool final : public ChartTool {
public:
    explicit LongShortPositionTool(bool isLong) : m_isLong(isLong) {}
    void pointerDown(ToolContext& context, const ToolPointer& p) override
    {
        // Place a default long position with a 1:1 reward/risk ratio.
        // The rectangle stays a consistent size on screen as the chart zooms.
        constexpr float widthPixels = 120.0f;
        constexpr float riskPixels = 50.0f;
        const ToolPoint target{
            context.chart.viewport().indexAtX(p.screen.x + widthPixels),
            context.chart.viewport().priceAtY(p.screen.y + (m_isLong ? -riskPixels : riskPixels))};
        context.drawings.add(std::make_unique<RangeDrawing>(
            p.chart, target, m_isLong ? Color{0.2f, 0.72f, 0.48f, 1.0f}
                                     : Color{0.88f, 0.34f, 0.38f, 1.0f}, true));
    }
private:
    bool m_isLong;
};
}
std::unique_ptr<ChartTool> createLongShortTool() { return std::make_unique<LongShortPositionTool>(true); }
std::unique_ptr<ChartTool> createShortPositionTool() { return std::make_unique<LongShortPositionTool>(false); }
} // namespace vc::tools
