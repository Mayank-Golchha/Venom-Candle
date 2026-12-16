#include "tools/builtin/BuiltinTools.h"

#include "tools/DrawingPrimitives.h"

namespace vc::tools {
namespace { class HorizontalLineTool final : public ChartTool {
public:
    void pointerDown(ToolContext& context, const ToolPointer& p) override {
        context.drawings.add(std::make_unique<HorizontalDrawing>(p.chart.price, Color{0.92f, 0.78f, 0.34f, 1.0f}));
    }
}; }
std::unique_ptr<ChartTool> createHorizontalLineTool() { return std::make_unique<HorizontalLineTool>(); }
} // namespace vc::tools
