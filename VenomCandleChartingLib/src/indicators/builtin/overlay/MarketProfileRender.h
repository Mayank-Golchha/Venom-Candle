#pragma once

#include "indicators/builtin/overlay/MarketProfile.h"
#include "charts/Chart.h"
#include "charts/ChartLayout.h"

namespace vc {

void drawMarketProfile(ImDrawList* drawList, const Chart& chart, const ChartLayout& layout,
                       const MarketProfileView& profile, float rangeLeft, float rangeRight,
                       bool fixedRange);

} // namespace vc
