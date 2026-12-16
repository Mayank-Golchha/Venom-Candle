#pragma once

namespace vc {

class ToolsMenu {
public:
    void draw(bool& showDOM, unsigned& newDOMWindows,
              bool& showTimeAndSales, unsigned& newTimeAndSalesWindows,
              bool supportsOptions, bool& showOptionsChain,
              unsigned& newOptionsChainWindows, bool& showStraddleChart,
              unsigned& newStraddleChartWindows, bool& showVannaCharm,
              unsigned& newVannaCharmWindows, bool& showOptionHeatmap,
              unsigned& newOptionHeatmapWindows, bool& showOptionsFlow,
              unsigned& newOptionsFlowWindows, bool& restoreChartRequested);
};

} // namespace vc
