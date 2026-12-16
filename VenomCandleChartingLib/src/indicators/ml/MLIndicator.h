#pragma once

#include <cstddef>
#include <span>
#include <string_view>
#include <vector>

#include "data/Candle.h"
#include "data/Instrument.h"
#include "data/Timeframe.h"
#include "indicators/api/Indicator.h"

namespace vc {

// Long historical input requested by an ML-backed indicator. A zero start
// timestamp means “ask the broker for all history it makes available”.
struct MLHistoryRequirements {
    Timeframe timeframe = Timeframe::minutes(1);
    TimestampNs fromTime = 0;
    std::size_t minimumBars = 0;
};

struct MLHistoricalData {
    Instrument instrument;
    Timeframe timeframe;
    std::vector<Candle> candles;
    bool complete = false;
};

// Base contract for ML indicators. They declare their history needs and
// receive the resulting candle window asynchronously, outside the chart draw
// loop. The concrete overlay/pane implementation still chooses Indicator::kind.
class MLIndicator : public Indicator {
public:
    [[nodiscard]] virtual MLHistoryRequirements historyRequirements() const noexcept = 0;
    virtual void onHistoricalData(MLHistoricalData data) = 0;
    virtual void onHistoricalDataError(std::string_view message) { (void)message; }
};

} // namespace vc
