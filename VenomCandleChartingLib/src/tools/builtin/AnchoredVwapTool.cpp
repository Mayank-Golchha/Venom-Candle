#include "tools/builtin/BuiltinTools.h"
#include "tools/DrawingPrimitives.h"

namespace vc::tools {
namespace {
class AnchoredVwapTool final : public ChartTool {
public:
    void pointerDown(ToolContext& context, const ToolPointer& p) override
    {
        if (!context.chart.series().empty())
            context.drawings.add(std::make_unique<AnchoredVwapDrawing>(p.chart, context.chart.series()));
    }
};
}
std::unique_ptr<ChartTool> createAnchoredVwapTool() { return std::make_unique<AnchoredVwapTool>(); }
} // namespace vc::tools
