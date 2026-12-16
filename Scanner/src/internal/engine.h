#pragma once

#include "internal/expression_impl.h"
#include "internal/thread_pool.h"
#include "venom/scanner/fundamentals.h"
#include "venom/scanner/indicators.h"
#include "venom/scanner/market_data.h"
#include "venom/scanner/options.h"
#include "venom/scanner/result.h"

#include <cstddef>
#include <span>
#include <string>
#include <vector>

namespace vc::scanner::detail {

struct PrepareInput {
    const MarketDataView* market = nullptr;
    const FundamentalStore* fundamentals = nullptr;
    const OptionsData* options = nullptr;
    TimestampNs asOf = kNoTimestamp;
};

// All data a single compiled program needs for a given universe. Columns are
// indexed by dense InstrumentId, so evaluation is a direct array lookup.
struct PreparedProgram {
    PreparedData data;
    std::vector<std::string> diagnostics;
};

// Prepares indicator, fundamental and option columns plus cross-sectional
// results for one program. Cross-sectional operands are prepared recursively.
[[nodiscard]] Result<void> prepareProgram(const ExpressionProgram& program,
                                           const PrepareInput& input,
                                           const IndicatorEngine& indicators,
                                           ThreadPool* pool,
                                           std::size_t chunkSize,
                                           std::span<const InstrumentId> ids,
                                           PreparedProgram& out);

} // namespace vc::scanner::detail
