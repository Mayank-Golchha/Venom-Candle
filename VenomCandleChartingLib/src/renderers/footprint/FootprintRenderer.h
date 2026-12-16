#pragma once

#include "charts/Chart.h"
#include "charts/ChartLayout.h"
#include "core/Config.h"

struct ImDrawList;

namespace vc {

// Draws the bid/ask footprint overlay for the candles in the visible range.
class FootprintRenderer {
public:
    void draw(ImDrawList* drawList, const Chart& chart,
              const ChartLayout& layout, const ChartStyle& style) const;
};

} // namespace vc
