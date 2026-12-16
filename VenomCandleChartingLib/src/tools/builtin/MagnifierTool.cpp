#include "tools/builtin/BuiltinTools.h"
#include "tools/ToolManager.h"

namespace vc::tools {
namespace {
class MagnifierTool final : public ChartTool {
public:
    void pointerDown(ToolContext& context, const ToolPointer& p) override
    { context.manager.zoomAt(context.chart, p.screen.x, p.screen.y, 1.5); }
};
}
std::unique_ptr<ChartTool> createMagnifierTool() { return std::make_unique<MagnifierTool>(); }
} // namespace vc::tools
