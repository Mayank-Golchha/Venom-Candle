#include "charts/ChartLayout.h"

#include <algorithm>

#include "indicators/api/IndicatorPane.h"

namespace vc {

ChartLayout computeChartLayout(double width, double height,
                               const ChartStyle& style,
                               std::span<const IndicatorPane> panes,
                               bool reserveHeaderAndToolbar,
                               bool showHeader,
                               bool showToolbar)
{
    ChartLayout layout;
    layout.width  = std::max(width,  1.0);
    layout.height = std::max(height, 1.0);
    layout.bounds = Rect{0.0, 0.0, layout.width, layout.height};

    const double priceAxisWidth = std::min(static_cast<double>(style.priceAxisWidth),
                                           layout.width * 0.4);
    const double timeAxisHeight = std::min(static_cast<double>(style.timeAxisHeight),
                                           layout.height * 0.3);
    constexpr double toolBarWidth = 42.0;
    constexpr double headerHeight = 44.0;

    const double leftGutter = reserveHeaderAndToolbar && showToolbar
        ? std::min(toolBarWidth, layout.width * 0.12) : 0.0;
    const double plotWidth  = std::max(layout.width - priceAxisWidth - leftGutter, 1.0);
    const double plotY = reserveHeaderAndToolbar && showHeader ? std::min(headerHeight, layout.height) : 0.0;
    const double contentHeight = std::max(layout.height - plotY, 1.0);
    // Allocate only whole panes that fit in the chart's pane budget. The old
    // code clamped the reserved total but still assigned every pane its full
    // height, which let later indicators render past the bottom of the window.
    const double paneBudget = std::min(layout.height * 0.6, contentHeight * 0.6);
    double panesHeight = 0.0;
    std::vector<bool> paneFits(panes.size(), false);
    for (std::size_t i = 0; i < panes.size(); ++i) {
        if (!panes[i].visible) continue;
        const double paneHeight = static_cast<double>(panes[i].heightPixels);
        if (paneHeight <= 0.0 || paneHeight > paneBudget - panesHeight) continue;
        paneFits[i] = true;
        panesHeight += paneHeight;
    }
    const double plotHeight = std::max(contentHeight - timeAxisHeight - panesHeight, 1.0);

    layout.header    = Rect{0.0, 0.0, layout.width, plotY};
    layout.toolBar   = Rect{0.0, plotY, leftGutter, contentHeight};
    layout.plot      = Rect{leftGutter, plotY, plotWidth, plotHeight};
    layout.priceAxis = Rect{leftGutter + plotWidth, plotY, layout.width - leftGutter - plotWidth, plotHeight};
    layout.timeAxis  = Rect{leftGutter, plotY + plotHeight + panesHeight,
                            plotWidth, timeAxisHeight};
    layout.corner    = Rect{leftGutter + plotWidth, plotY + plotHeight + panesHeight,
                            layout.width - leftGutter - plotWidth,
                            timeAxisHeight};

    // Build per-pane rectangles stacked below the main plot.
    double paneY = plotY + plotHeight;
    for (std::size_t i = 0; i < panes.size(); ++i) {
        if (!paneFits[i]) {
            layout.panes.push_back({});
            continue;
        }
        const double ph = static_cast<double>(panes[i].heightPixels);
        ChartLayout::PaneRect pr;
        pr.plot = Rect{leftGutter,  paneY, plotWidth,                            ph};
        pr.axis = Rect{leftGutter + plotWidth, paneY, layout.width - leftGutter - plotWidth, ph};
        layout.panes.push_back(pr);
        paneY += ph;
    }

    return layout;
}

} // namespace vc
