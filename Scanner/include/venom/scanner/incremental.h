#pragma once

// IncrementalScanner — avoids recalculating instruments whose data has not
// changed since the last call to run(). It tracks the data-revision counter
// published by MarketDataStore and re-evaluates only those instruments whose
// counter changed. The first call always evaluates every instrument.
//
// Thread safety: a single IncrementalScanner serialises calls to run().
// Independent instances can run concurrently.

#include "venom/scanner/fundamentals.h"
#include "venom/scanner/market_data.h"
#include "venom/scanner/options.h"
#include "venom/scanner/result.h"
#include "venom/scanner/scanner.h"
#include "venom/scanner/universe.h"

#include <cstdint>
#include <memory>
#include <vector>

namespace vc::scanner {

struct IncrementalStats {
    std::size_t universeSize   = 0;
    std::size_t evaluated      = 0;  // instruments that were re-evaluated
    std::size_t cached         = 0;  // instruments whose result was reused
    std::size_t matched        = 0;
    std::size_t returned       = 0;
    std::uint64_t totalNs      = 0;
};

struct IncrementalResult {
    std::vector<InstrumentResult> rows;
    IncrementalStats              stats;
    std::vector<std::string>      diagnostics;
    TimestampNs                   timestamp = kNoTimestamp;
};

class IncrementalScanner {
public:
    explicit IncrementalScanner(ScannerConfig config = {});
    ~IncrementalScanner();

    IncrementalScanner(const IncrementalScanner&) = delete;
    IncrementalScanner& operator=(const IncrementalScanner&) = delete;

    [[nodiscard]] Scanner& scanner() noexcept;
    [[nodiscard]] const Scanner& scanner() const noexcept;

    // Reset cached results so the next run() re-evaluates every instrument.
    void reset();

    // Run the scanner, reusing cached results for unchanged instruments.
    // `changed` is an optional caller-supplied list of instrument IDs known
    // to have new data. When non-empty it is merged with the revision-based
    // detection so the caller does not have to touch every instrument.
    [[nodiscard]] Result<IncrementalResult> run(
        const ScannerDefinition&  definition,
        const Universe&           universe,
        const MarketDataStore&    market,
        const FundamentalStore*   fundamentals = nullptr,
        const OptionsData*        options      = nullptr,
        std::span<const InstrumentId> changed  = {},
        const RunOptions&         runOptions   = {});

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace vc::scanner
