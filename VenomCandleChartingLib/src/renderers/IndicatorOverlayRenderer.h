#pragma once

#include "charts/ChartLayout.h"

// Forward declarations to avoid pulling in heavy headers.
struct ImDrawList;

namespace vc {

class Chart;

// Renders overlay indicators (lines, bands) and pane indicators (lines,
// histograms) using ImGui draw lists (which route through the Vulkan backend).
// Call once per frame after commitIndicators(), before endFrame().
class IndicatorOverlayRenderer {
public:
    // Draw all overlay indicators onto the main chart plot.
    void drawOverlays(ImDrawList* dl, const Chart& chart, const ChartLayout& layout) const;

    // Draw all pane indicators (one panel per IndicatorPane).
    // `style` controls the pane background, grid, axis strip and text colors.
    void drawPanes(ImDrawList* dl, const Chart& chart, const ChartLayout& layout,
                   const ChartStyle& style) const;


private:
    // Helpers
    static float xForIndex(double idx, double leftIndex,
                           double pixelsPerCandle, float plotX) noexcept;
    static float yForValue(double value, double vmin, double vmax,
                           float plotY, float plotH) noexcept;

    void drawLines(ImDrawList* dl,
                   const struct IndicatorLine* lines, std::size_t lineCount,
                   double leftIndex, double pixelsPerCandle,
                   float plotX, float plotY, float plotH,
                   double vmin, double vmax) const;

    void drawBands(ImDrawList* dl,
                   const struct IndicatorBand* bands, std::size_t bandCount,
                   double leftIndex, double pixelsPerCandle,
                   float plotX, float plotY, float plotW, float plotH,
                   double vmin, double vmax) const;

    void drawBars(ImDrawList* dl,
                  const struct IndicatorBar* bars, std::size_t barCount,
                  double leftIndex, double pixelsPerCandle, float plotX,
                  float plotY, float plotH,
                  double vmin, double vmax) const;
    void drawCandles(ImDrawList* dl, const struct IndicatorCandle* candles, std::size_t count,
                     double leftIndex, double pixelsPerCandle, float plotX, float plotY, float plotH,
                     double vmin, double vmax) const;
};

} // namespace vc
