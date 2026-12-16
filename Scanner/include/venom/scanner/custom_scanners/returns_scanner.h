#pragma once

#include "venom/scanner/market_data.h"
#include "venom/scanner/ranking.h"
#include "venom/scanner/universe.h"

#include <cstddef>
#include <vector>

namespace vc::scanner::custom_scanners {

enum class ReturnDirection { Winners, Losers };

struct ReturnScanOptions {
    int months = 1; // Supported values: 1, 2, 3, 6, 12 calendar months.
    ReturnDirection direction = ReturnDirection::Winners;
    std::size_t limit = 20; // 0 returns the full ranked universe.
    Timeframe timeframe = Timeframe::Day1;
};

struct ReturnScanRow {
    InstrumentId id = kInvalidInstrument;
    double returnPct = kNaN;
    std::size_t rank = 0;
};

struct ReturnScanResult {
    std::string universe;
    int months = 1;
    ReturnDirection direction = ReturnDirection::Winners;
    std::vector<ReturnScanRow> rows;
};

// Ranks instruments in a supplied universe by close-to-close return over the
// selected calendar-month window. Missing/insufficient histories are omitted.
class ReturnsScanner {
public:
    [[nodiscard]] static Result<ReturnScanResult> scan(
        const Universe& universe,
        const MarketDataStore& market,
        const ReturnScanOptions& options = {});
};

} // namespace vc::scanner::custom_scanners
