#include "tools/builtin/BuiltinTools.h"

#include "tools/DrawingPrimitives.h"
#include "tools/builtin/TwoPointGesture.h"

namespace vc::tools {
namespace {
class FibonacciTool final : public ChartTool {
public:
    void pointerDown(ToolContext& context, const ToolPointer& p) override
    {
        ToolPoint end;
        if (m_gesture.press(p, end)) commit(context, end);
    }
    void pointerMove(ToolContext&, const ToolPointer& p) override { m_gesture.move(p); }
    void pointerUp(ToolContext& context, const ToolPointer& p) override
    { ToolPoint end; if (m_gesture.release(p, end)) commit(context, end); }
    void cancel() override { m_gesture.reset(); }
    void drawPreview(ImDrawList* dl, const Chart& chart, const ChartLayout& layout) const override
    { if (m_gesture.active()) FibonacciDrawing(m_gesture.anchor(), m_gesture.preview(), Color{0.85f, 0.68f, 0.38f, 1.0f}).draw(dl, chart, layout); }
private:
    void commit(ToolContext& context, ToolPoint end)
    { context.drawings.add(std::make_unique<FibonacciDrawing>(m_gesture.anchor(), end, Color{0.85f, 0.68f, 0.38f, 1.0f})); m_gesture.reset(); }
    TwoPointGesture m_gesture;
};
}
std::unique_ptr<ChartTool> createFibonacciTool() { return std::make_unique<FibonacciTool>(); }
} // namespace vc::tools
