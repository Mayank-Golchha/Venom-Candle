#pragma once

#include "charts/Chart.h"
#include "charts/ChartLayout.h"
#include "core/Config.h"
#include "ui/InputState.h"

namespace vc {

// Translates mouse gestures into ChartViewport operations:
//   drag             -> pan time and price
//   wheel            -> zoom time (Shift/Ctrl: zoom price)
//   wheel over axis  -> zoom that axis
//   double click     -> reset view / auto price scale
class ChartInteraction {
public:
    explicit ChartInteraction(const InteractionConfig& config);

    void update(Chart& chart, const ChartLayout& layout, const InputState& input);
    void panPriceWithHeldWheel(Chart& chart, const ChartLayout& layout, const InputState& input) const;

private:
    enum class DragMode {
        None,
        Chart,
        PriceAxis,
        TimeAxis,
    };

    InteractionConfig m_config;
    DragMode m_drag = DragMode::None;
    double m_lastMouseX = 0.0;
    double m_lastMouseY = 0.0;
};

} // namespace vc
