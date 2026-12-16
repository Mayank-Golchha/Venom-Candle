#include "tools/builtin/BuiltinTools.h"
#include "tools/DrawingPrimitives.h"

namespace vc::tools {
namespace {
class TextTool final : public ChartTool {
public:
    void pointerDown(ToolContext& context, const ToolPointer& p) override
    { context.drawings.add(std::make_unique<LabelDrawing>(p.chart, "Text", Color{0.91f, 0.79f, 0.43f, 1.0f})); }
};
}
std::unique_ptr<ChartTool> createTextTool() { return std::make_unique<TextTool>(); }
} // namespace vc::tools
