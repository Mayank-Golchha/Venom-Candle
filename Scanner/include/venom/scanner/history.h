#pragma once

#include "venom/scanner/fundamentals.h"
#include "venom/scanner/market_data.h"
#include "venom/scanner/options.h"
#include "venom/scanner/result.h"
#include "venom/scanner/scanner.h"
#include "venom/scanner/universe.h"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace vc::scanner {

struct HistoricalDataset {
    MarketDataStore market;
    FundamentalStore fundamentals;
    UniverseTimeline universe;
    OptionsData options;
};

struct HistoricalRunOptions {
    TimestampNs start = kNoTimestamp;
    TimestampNs end = kNoTimestamp;
    TimestampNs step = 0; // 0 => use timestamps found in the data
    std::size_t warmupBars = 0;
    std::size_t maxFrames = 0;
    std::uint64_t maxExecutionMs = 0;
    bool includeValues = true;
};

struct HistoricalFrame {
    TimestampNs timestamp = kNoTimestamp;
    ScannerResult result;
};

struct HistoricalScanResult {
    std::vector<HistoricalFrame> frames;
    std::uint64_t elapsedNs = 0;
    std::size_t timestampsEvaluated = 0;
    std::size_t lookaheadRejected = 0;
    std::vector<std::string> diagnostics;
};

// Replays the same compiled definition over historical bars. Each frame uses a
// MarketDataView at the frame timestamp, so snapshot, fundamental and option
// data after that timestamp is invisible.
class HistoricalScanner {
public:
    [[nodiscard]] static Result<HistoricalScanResult> run(
        Scanner& scanner,
        const ScannerDefinition& definition,
        const HistoricalDataset& dataset,
        const HistoricalRunOptions& options = {});
};

} // namespace vc::scanner
