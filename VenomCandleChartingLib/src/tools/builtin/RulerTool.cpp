#include "tools/builtin/BuiltinTools.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <optional>
#include <string>

#include "tools/DrawingPrimitives.h"

namespace vc::tools {
namespace {
ImVec2 rulerScreenPoint(const ToolPoint& point, const Chart& chart)
{
    return {static_cast<float>(chart.viewport().xForIndex(point.index)),
            static_cast<float>(chart.viewport().yForPrice(point.price))};
}

void drawRulerRectangle(ImDrawList* dl, const Chart& chart, const ChartLayout& layout,
                        ToolPoint first, ToolPoint second, const std::string& label)
{
    const ImVec2 a = rulerScreenPoint(first, chart), b = rulerScreenPoint(second, chart);
    const ImVec2 topLeft{std::min(a.x, b.x), std::min(a.y, b.y)};
    const ImVec2 bottomRight{std::max(a.x, b.x), std::max(a.y, b.y)};
    constexpr ImU32 fillColor = IM_COL32(50, 132, 246, 48);
    constexpr ImU32 borderColor = IM_COL32(75, 159, 255, 235);
    dl->PushClipRect({static_cast<float>(layout.plot.x), static_cast<float>(layout.plot.y)},
                     {static_cast<float>(layout.plot.right()), static_cast<float>(layout.plot.bottom())}, true);
    dl->AddRectFilled(topLeft, bottomRight, fillColor);
    dl->AddRect(topLeft, bottomRight, borderColor, 0.0f, 0, 1.5f);
    dl->AddCircleFilled(a, 2.5f, borderColor);
    dl->AddCircleFilled(b, 2.5f, borderColor);

    const ImVec2 textSize = ImGui::CalcTextSize(label.c_str());
    const ImVec2 textPos{topLeft.x + 6.0f, topLeft.y + 5.0f};
    const ImVec2 badgeMin{textPos.x - 4.0f, textPos.y - 2.0f};
    const ImVec2 badgeMax{textPos.x + textSize.x + 4.0f, textPos.y + textSize.y + 2.0f};
    dl->AddRectFilled(badgeMin, badgeMax, IM_COL32(22, 54, 92, 235), 3.0f);
    dl->AddText(textPos, IM_COL32(225, 239, 255, 255), label.c_str());
    dl->PopClipRect();
}

class RulerMeasurementDrawing final : public Drawing {
public:
    RulerMeasurementDrawing(ToolPoint first, ToolPoint second, std::string label)
        : Drawing({0.28f, 0.58f, 0.96f, 1.0f}), m_first(first), m_second(second), m_label(std::move(label)) {}

    void draw(ImDrawList* dl, const Chart& chart, const ChartLayout& layout) const override
    {
        drawRulerRectangle(dl, chart, layout, m_first, m_second, m_label);
    }

    [[nodiscard]] double hitDistance(ImVec2 point, const Chart& chart) const override
    {
        const ImVec2 a = rulerScreenPoint(m_first, chart), b = rulerScreenPoint(m_second, chart);
        const float left = std::min(a.x, b.x), right = std::max(a.x, b.x);
        const float top = std::min(a.y, b.y), bottom = std::max(a.y, b.y);
        if (point.x >= left && point.x <= right && point.y >= top && point.y <= bottom) return 0.0;
        const double dx = std::max({static_cast<double>(left - point.x), 0.0,
                                    static_cast<double>(point.x - right)});
        const double dy = std::max({static_cast<double>(top - point.y), 0.0,
                                    static_cast<double>(point.y - bottom)});
        return std::hypot(dx, dy);
    }

private:
    ToolPoint m_first, m_second;
    std::string m_label;
};

class RulerTool final : public ChartTool {
public:
    void pointerDown(ToolContext& context, const ToolPointer& p) override
    {
        if (m_anchor && !m_dragging) { commit(context, p.chart); return; }
        m_anchor = p.chart; m_preview = p.chart; m_start = p.screen; m_dragging = true; m_moved = false;
    }
    void pointerMove(ToolContext&, const ToolPointer& p) override
    {
        if (!m_anchor) return;
        m_preview = p.chart;
        if (m_dragging && std::hypot(p.screen.x - m_start.x, p.screen.y - m_start.y) > 3.0f) m_moved = true;
    }
    void pointerUp(ToolContext& context, const ToolPointer& p) override
    {
        if (!m_anchor || !m_dragging) return;
        m_preview = p.chart; m_dragging = false;
        if (m_moved) commit(context, p.chart);
    }
    void cancel() override { m_anchor.reset(); m_dragging = false; }
    void drawPreview(ImDrawList* dl, const Chart& chart, const ChartLayout& layout) const override
    {
        if (!m_anchor) return;
        drawRulerRectangle(dl, chart, layout, *m_anchor, m_preview, measurementLabel(m_preview));
    }
private:
    [[nodiscard]] std::string measurementLabel(ToolPoint point) const
    {
        if (!m_anchor) return {};
        char label[80];
        std::snprintf(label, sizeof(label), "Price %.3f  |  %.1f bars", point.price - m_anchor->price,
                      point.index - m_anchor->index);
        return label;
    }

    void commit(ToolContext& context, ToolPoint point)
    {
        if (!m_anchor) return;
        context.drawings.add(std::make_unique<RulerMeasurementDrawing>(
            *m_anchor, point, measurementLabel(point)));
        m_anchor.reset(); m_dragging = false; m_moved = false;
    }
    std::optional<ToolPoint> m_anchor;
    ToolPoint m_preview;
    ImVec2 m_start{};
    bool m_dragging = false;
    bool m_moved = false;
};
}
std::unique_ptr<ChartTool> createRulerTool() { return std::make_unique<RulerTool>(); }
} // namespace vc::tools
