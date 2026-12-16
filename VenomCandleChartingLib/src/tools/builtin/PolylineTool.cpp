#include "tools/builtin/BuiltinTools.h"

#include <optional>
#include <cmath>
#include <vector>

#include "tools/DrawingPrimitives.h"

namespace vc::tools {
namespace {
class PolylineTool final : public ChartTool {
public:
    void pointerDown(ToolContext&, const ToolPointer& p) override
    {
        if (m_points.empty() || std::abs(m_points.back().index - p.chart.index) > 0.01 ||
            std::abs(m_points.back().price - p.chart.price) > 1e-9) m_points.push_back(p.chart);
        m_preview = p.chart;
    }
    void pointerMove(ToolContext&, const ToolPointer& p) override { m_preview = p.chart; }
    void doubleClick(ToolContext& context, const ToolPointer&) override { finish(context); }
    void cancel() override { m_points.clear(); }
    void drawPreview(ImDrawList* dl, const Chart& chart, const ChartLayout&) const override
    {
        if (m_points.empty()) return;
        std::vector<ImVec2> points;
        points.reserve(m_points.size() + 1);
        for (const auto& p : m_points) points.push_back({static_cast<float>(chart.viewport().xForIndex(p.index)),
                                                        static_cast<float>(chart.viewport().yForPrice(p.price))});
        points.push_back({static_cast<float>(chart.viewport().xForIndex(m_preview.index)),
                          static_cast<float>(chart.viewport().yForPrice(m_preview.price))});
        if (points.size() > 1) dl->AddPolyline(points.data(), static_cast<int>(points.size()), IM_COL32(185, 205, 235, 200), ImDrawFlags_None, 1.6f);
    }
private:
    void finish(ToolContext& context)
    {
        if (m_points.size() > 1) context.drawings.add(std::make_unique<PolylineDrawing>(m_points, Color{0.75f, 0.83f, 0.95f, 1.0f}));
        m_points.clear();
    }
    std::vector<ToolPoint> m_points;
    ToolPoint m_preview;
};
}
std::unique_ptr<ChartTool> createPolylineTool() { return std::make_unique<PolylineTool>(); }
} // namespace vc::tools
