#pragma once

#include "data/Timeframe.h"

namespace vc {

class AppConfig;
class ChartLayout;

struct TimeframeAction {
    bool      changed  = false;
    Timeframe newTimeframe;
};

// A compact toolbar drawn at the very top of the chart window showing
// common timeframe buttons.  Clicking one requests a timeframe switch.
class TimeframeToolbar {
public:
    [[nodiscard]] TimeframeAction draw(const Timeframe& current,
                                       const ChartLayout& layout);
};

} // namespace vc
