#pragma once

#include <cstddef>
#include <utility>
#include <vector>
#include "charts/ChartLayout.h"

namespace vc {

class Chart;

// Result of one legend draw() call.
struct LegendAction {
    std::vector<std::size_t> removeOverlays;  // indices to erase from chart.overlays()
    std::vector<std::pair<std::size_t, std::size_t>> removePaneIndicators;
};

// TradingView-style indicator legend drawn in the top-left of the plot area.
// Shows each visible overlay indicator with:
//   • a color swatch
//   • name + current value
//   • ⚙ (settings) icon  — opens that indicator's settings popup
//   • ✕ (remove) icon    — queues removal
class IndicatorLegend {
public:
    // Call once per frame inside an active ImGui frame.
    // Returns actions that Application must execute (removal, etc.)
    [[nodiscard]] LegendAction draw(Chart& chart, const ChartLayout& layout);

private:
    // Index of the indicator whose settings popup is currently open (-1 = none).
    int m_openSettingsIdx = -1;
    int m_openPaneIdx = -1;
    int m_openPaneIndicatorIdx = -1;
};

} // namespace vc
