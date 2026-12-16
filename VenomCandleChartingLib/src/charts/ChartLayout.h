#pragma once

#include <span>
#include <vector>

#include "core/Config.h"
#include "utils/Rect.h"

namespace vc {

class IndicatorPane;

// Pixel-space split between the plot area, the axes, and optional pane panels.
struct ChartLayout {
    Rect bounds; // outer panel clip rectangle
    Rect header;
    Rect toolBar;
    Rect plot;
    Rect priceAxis;
    Rect timeAxis;
    Rect corner;
    double width  = 0.0;
    double height = 0.0;

    // One entry per visible IndicatorPane, in the same order as Chart::panes().
    struct PaneRect {
        Rect plot;        // the drawable area
        Rect axis;        // right-hand price axis strip
    };
    std::vector<PaneRect> panes;
};

ChartLayout computeChartLayout(double width, double height,
                               const ChartStyle& style,
                               std::span<const IndicatorPane> panes = {},
                               bool reserveHeaderAndToolbar = true,
                               bool showHeader = true,
                               bool showToolbar = true);

} // namespace vc
