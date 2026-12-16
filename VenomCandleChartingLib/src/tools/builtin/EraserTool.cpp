#include "tools/builtin/BuiltinTools.h"
#include "tools/ToolManager.h"

namespace vc::tools {
namespace {
class EraserTool final : public ChartTool {
public:
    void pointerDown(ToolContext& context, const ToolPointer& p) override
    { m_erasing = true; context.manager.clearSelection(); context.drawings.eraseNearest(p.screen, context.chart); }
    void pointerMove(ToolContext& context, const ToolPointer& p) override
    { if (m_erasing) context.drawings.eraseNearest(p.screen, context.chart); }
    void pointerUp(ToolContext&, const ToolPointer&) override { m_erasing = false; }
    void cancel() override { m_erasing = false; }
private:
    bool m_erasing = false;
};
}
std::unique_ptr<ChartTool> createEraserTool() { return std::make_unique<EraserTool>(); }
} // namespace vc::tools
