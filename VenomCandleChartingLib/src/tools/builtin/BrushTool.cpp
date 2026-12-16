#include "tools/builtin/BuiltinTools.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

#include "tools/DrawingPrimitives.h"
#include "tools/ToolManager.h"

namespace vc::tools {
namespace {
class BrushTool final : public ChartTool {
public:
    void pointerDown(ToolContext&, const ToolPointer& p) override { m_points.clear(); m_points.push_back(p.chart); m_last = p.screen; m_drawing = true; }
    void pointerMove(ToolContext&, const ToolPointer& p) override
    {
        if (!m_drawing) return;
        if (std::hypot(p.screen.x - m_last.x, p.screen.y - m_last.y) >= 3.0f) {
            m_points.push_back(p.chart); m_last = p.screen;
        }
    }
    void pointerUp(ToolContext& context, const ToolPointer& p) override
    {
        if (!m_drawing) return;
        m_points.push_back(p.chart);
        if (m_points.size() > 1) context.drawings.add(std::make_unique<PolylineDrawing>(m_points, Color{0.92f, 0.68f, 0.36f, 1.0f}));
        m_points.clear(); m_drawing = false;
    }
    void cancel() override { m_points.clear(); m_drawing = false; }
    void drawPreview(ImDrawList* dl, const Chart& chart, const ChartLayout&) const override
    {
        if (m_points.size() < 2) return;
        std::vector<ImVec2> points; points.reserve(m_points.size());
        for (const auto& p : m_points) points.push_back({static_cast<float>(chart.viewport().xForIndex(p.index)), static_cast<float>(chart.viewport().yForPrice(p.price))});
        dl->AddPolyline(points.data(), static_cast<int>(points.size()), IM_COL32(235, 175, 95, 200), ImDrawFlags_None, 2.2f);
    }
private:
    std::vector<ToolPoint> m_points;
    ImVec2 m_last{};
    bool m_drawing = false;
};

class RectangleTool final : public ChartTool {
public:
    void pointerDown(ToolContext& context, const ToolPointer& pointer) override
    {
        if (!m_anchor) {
            m_anchor = pointer.chart;
            m_preview = pointer.chart;
            m_color = context.manager.activeStyle().color;
            return;
        }
        if (std::abs(pointer.chart.index - m_anchor->index) > 1e-9 ||
            std::abs(pointer.chart.price - m_anchor->price) > 1e-9) {
            context.drawings.add(std::make_unique<RectangleDrawing>(*m_anchor, pointer.chart, m_color));
            m_anchor.reset();
        }
    }

    void pointerMove(ToolContext&, const ToolPointer& pointer) override
    {
        if (m_anchor) m_preview = pointer.chart;
    }

    void cancel() override { m_anchor.reset(); }

    void drawPreview(ImDrawList* drawList, const Chart& chart, const ChartLayout&) const override
    {
        if (!m_anchor) return;
        const ImVec2 first{static_cast<float>(chart.viewport().xForIndex(m_anchor->index)),
                           static_cast<float>(chart.viewport().yForPrice(m_anchor->price))};
        const ImVec2 second{static_cast<float>(chart.viewport().xForIndex(m_preview.index)),
                            static_cast<float>(chart.viewport().yForPrice(m_preview.price))};
        const ImVec2 min{std::min(first.x, second.x), std::min(first.y, second.y)};
        const ImVec2 max{std::max(first.x, second.x), std::max(first.y, second.y)};
        const ImU32 outline = IM_COL32(static_cast<int>(m_color.r * 255.0f),
            static_cast<int>(m_color.g * 255.0f), static_cast<int>(m_color.b * 255.0f), 210);
        const ImU32 fill = IM_COL32(static_cast<int>(m_color.r * 255.0f),
            static_cast<int>(m_color.g * 255.0f), static_cast<int>(m_color.b * 255.0f), 28);
        drawList->AddRectFilled(min, max, fill);
        drawList->AddRect(min, max, outline, 0.0f, 0, 2.0f);
    }

private:
    std::optional<ToolPoint> m_anchor;
    ToolPoint m_preview;
    Color m_color{0.72f, 0.79f, 0.9f, 1.0f};
};
}
std::unique_ptr<ChartTool> createBrushTool() { return std::make_unique<BrushTool>(); }
std::unique_ptr<ChartTool> createRectangleTool() { return std::make_unique<RectangleTool>(); }
} // namespace vc::tools
