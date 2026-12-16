#include "ui/ChartInteraction.h"

#include <cmath>

namespace vc {

ChartInteraction::ChartInteraction(const InteractionConfig& config)
    : m_config(config)
{
}

void ChartInteraction::update(Chart& chart, const ChartLayout& layout, const InputState& input)
{
    ChartViewport& viewport = chart.viewport();

    const bool overPlot = layout.plot.contains(input.mouseX, input.mouseY);
    const bool overPriceAxis = layout.priceAxis.contains(input.mouseX, input.mouseY);
    const bool overTimeAxis = layout.timeAxis.contains(input.mouseX, input.mouseY);

    if (input.resetView) {
        chart.resetView();
        m_drag = DragMode::None;
        return;
    }

    if (input.doubleClicked && (overPlot || overPriceAxis || overTimeAxis)) {
        if (overPriceAxis) {
            viewport.resetPriceScale();
        } else {
            chart.resetView();
        }
        m_drag = DragMode::None;
        return;
    }

    if (input.mouseClicked[0] && !input.wantsMouse) {
        if (overPlot) {
            m_drag = DragMode::Chart;
        } else if (overPriceAxis) {
            m_drag = DragMode::PriceAxis;
        } else if (overTimeAxis) {
            m_drag = DragMode::TimeAxis;
        } else {
            m_drag = DragMode::None;
        }
        m_lastMouseX = input.mouseX;
        m_lastMouseY = input.mouseY;
    }

    if (!input.mouseDown[0]) {
        m_drag = DragMode::None;
    }

    if (m_drag != DragMode::None && input.mouseDown[0]) {
        const double deltaX = input.mouseX - m_lastMouseX;
        const double deltaY = input.mouseY - m_lastMouseY;

        switch (m_drag) {
        case DragMode::Chart:
            viewport.panTime(deltaX);
            viewport.panPrice(deltaY);
            break;
        case DragMode::PriceAxis:
            viewport.panPrice(deltaY);
            break;
        case DragMode::TimeAxis:
            viewport.panTime(deltaX);
            break;
        case DragMode::None:
            break;
        }

        m_lastMouseX = input.mouseX;
        m_lastMouseY = input.mouseY;
    }

    if (input.wantsMouse) {
        return;
    }

    if (std::abs(input.wheelHorizontal) > 0.0 && overPlot) {
        viewport.panTime(input.wheelHorizontal * 40.0);
    }

    if (input.wheel != 0.0 && !input.mouseDown[0]) {
        const double factor = std::exp(input.wheel * m_config.wheelZoomSensitivity);
        if (overPriceAxis || (overPlot && (input.shift || input.ctrl))) {
            viewport.zoomPriceAt(input.mouseY, factor);
        } else if (overTimeAxis || overPlot) {
            viewport.zoomTimeAt(input.mouseX, factor);
        }
    }
}

void ChartInteraction::panPriceWithHeldWheel(Chart& chart, const ChartLayout& layout,
                                             const InputState& input) const
{
    if (!input.mouseDown[0] || std::abs(input.wheel) <= 0.0 ||
        !layout.plot.contains(input.mouseX, input.mouseY)) return;
    // Wheel-up is positive in ImGui. A negative pan delta makes the visible
    // chart content move down, matching the held-click two-finger gesture.
    chart.viewport().panPrice(-input.wheel * 40.0);
}

} // namespace vc
