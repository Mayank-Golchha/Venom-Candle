#include "tools/builtin/BuiltinTools.h"
#include "tools/DrawingPrimitives.h"

namespace vc::tools {
namespace {
class FlagTool final : public ChartTool {
public:
    void pointerDown(ToolContext& context, const ToolPointer& p) override
    { context.drawings.add(std::make_unique<LabelDrawing>(p.chart, "", Color{0.88f, 0.36f, 0.39f, 1.0f}, true)); }
};
}
std::unique_ptr<ChartTool> createFlagTool() { return std::make_unique<FlagTool>(); }
} // namespace vc::tools
