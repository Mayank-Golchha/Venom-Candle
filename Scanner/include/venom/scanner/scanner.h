#pragma once

#include "venom/scanner/config.h"
#include "venom/scanner/expression.h"
#include "venom/scanner/fundamentals.h"
#include "venom/scanner/indicators.h"
#include "venom/scanner/market_data.h"
#include "venom/scanner/options.h"
#include "venom/scanner/result.h"
#include "venom/scanner/universe.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>


namespace vc::scanner {

struct NamedExpression {
    std::string name;
    std::string text;
    CompiledExpression expression;
};

struct ScoreComponent {
    std::string name;
    std::string text;
    double weight = 1.0;
    CompiledExpression expression;
};

// ── C++ callable types (no string parsing) ────────────────────────────────────
// These are the types used by ScannerBuilder / condition.h.
// All three take (id, view, indicators) instead of a string expression.
//
// CppFilterFn   — returns true if the instrument passes the filter.
// CppScalarFn   — returns a double for ranking/scoring.
// CppValueEntry — a named scalar accessor for per-row output values.

using CppFilterFn = std::function<bool(InstrumentId,
                                        const MarketDataView&,
                                        const IndicatorEngine&)>;

using CppScalarFn = std::function<double(InstrumentId,
                                          const MarketDataView&,
                                          const IndicatorEngine&)>;

struct CppValueEntry {
    std::string name;
    CppScalarFn fn;
};

// A reusable scanner definition. It can be created from text, JSON, or the
// structured C++ API. Compilation is performed once; run() never parses.
//
// String-based path:  use fromText() / fromJson() / compile().
// C++ callable path:  populate cppFilter / cppRankBy / cppValues directly
//                     (or use ScannerBuilder from condition.h).
//                     When cppFilter is set, filterText/filter are ignored.
struct ScannerDefinition {
    std::string name;
    std::string universe;       // optional universe name, e.g. NIFTY50
    std::string filterText;
    CompiledExpression filter;

    std::string rankByText;
    CompiledExpression rankBy;
    bool rankAscending = false;
    std::size_t limit = 0;

    std::vector<NamedExpression> values;
    std::vector<ScoreComponent> scoreComponents;
    bool includeValues = true;

    // ── C++ callable path (set by ScannerBuilder / condition.h) ─────────────
    CppFilterFn                cppFilter;   // if set, overrides filter
    CppScalarFn                cppRankBy;   // if set, overrides rankBy
    std::vector<CppValueEntry> cppValues;   // appended to values output

    [[nodiscard]] static Result<ScannerDefinition> fromText(
        std::string_view text,
        const ScannerConfig& config = ScannerConfig{},
        const IndicatorEngine* indicators = nullptr);

    [[nodiscard]] static Result<ScannerDefinition> fromJson(
        std::string_view json,
        const ScannerConfig& config = ScannerConfig{},
        const IndicatorEngine* indicators = nullptr);

    [[nodiscard]] std::string toJson() const;
    [[nodiscard]] Result<void> compile(const ScannerConfig& config,
                                       const IndicatorEngine& indicators);
};

struct RunOptions {
    TimestampNs asOf = kNoTimestamp;
    std::size_t warmupBars = 0;
    std::uint64_t maxExecutionMs = 0;
    std::size_t maxResults = 0;
    bool includeValues = true;
    bool returnAll = false;
    bool parallel = true;
    const std::atomic<bool>* cancel = nullptr;
};

struct ConditionValue {
    std::string name;
    Value value;
};

struct InstrumentResult {
    InstrumentId id = kInvalidInstrument;
    std::string symbol;
    bool matched = false;

    Value filterValue;
    Value rankValue;
    Value score;
    std::size_t rank = 0;

    std::vector<ConditionValue> values;
    std::string error;
    TimestampNs timestamp = kNoTimestamp;
};

struct ScanStats {
    std::size_t universeSize = 0;
    std::size_t evaluated = 0;
    std::size_t matched = 0;
    std::size_t returned = 0;
    std::size_t threads = 1;
    std::size_t indicatorColumns = 0;
    std::size_t fundamentalColumns = 0;
    std::size_t optionColumns = 0;
    std::size_t crossSectionalColumns = 0;
    std::uint64_t prepareNs = 0;
    std::uint64_t evaluateNs = 0;
    std::uint64_t rankNs = 0;
    std::uint64_t totalNs = 0;
    bool cancelled = false;
    bool timedOut = false;
};

struct ScannerResult {
    std::vector<InstrumentResult> rows;
    ScanStats stats;
    std::vector<std::string> diagnostics;
    TimestampNs timestamp = kNoTimestamp;

    [[nodiscard]] std::string toJson() const;
};

// Thread-safe for concurrent run() calls? Each Scanner owns an execution pool
// and scratch state, so a single Scanner serializes runs while independent
// Scanner instances run concurrently without shared mutable state.
class Scanner {
public:
    explicit Scanner(ScannerConfig config = {});
    ~Scanner();

    Scanner(const Scanner&) = delete;
    Scanner& operator=(const Scanner&) = delete;
    Scanner(Scanner&&) noexcept;
    Scanner& operator=(Scanner&&) noexcept;

    [[nodiscard]] const ScannerConfig& config() const noexcept;
    [[nodiscard]] ScannerConfig& config() noexcept;
    [[nodiscard]] IndicatorEngine& indicators() noexcept;
    [[nodiscard]] const IndicatorEngine& indicators() const noexcept;

    [[nodiscard]] Result<CompiledExpression> compile(std::string_view expression) const;

    [[nodiscard]] Result<Universe> resolveUniverse(const ScannerDefinition& definition,
                                                   const UniverseManager& manager,
                                                   const MarketDataStore& market,
                                                   const FundamentalStore* fundamentals = nullptr,
                                                   const OptionsData* options = nullptr);

    [[nodiscard]] Result<ScannerResult> run(const ScannerDefinition& definition,
                                            const Universe& universe,
                                            const MarketDataStore& market,
                                            const FundamentalStore* fundamentals = nullptr,
                                            const OptionsData* options = nullptr,
                                            const RunOptions& runOptions = {});

    [[nodiscard]] Result<ScannerResult> run(const ScannerDefinition& definition,
                                            const MarketDataView& market,
                                            const FundamentalStore* fundamentals = nullptr,
                                            const OptionsData* options = nullptr,
                                            const RunOptions& runOptions = {});

    [[nodiscard]] Result<ScannerResult> run(const ScannerDefinition& definition,
                                            const Universe& universe,
                                            const MarketDataView& market,
                                            const FundamentalStore* fundamentals = nullptr,
                                            const OptionsData* options = nullptr,
                                            const RunOptions& runOptions = {});

    [[nodiscard]] Result<ScannerResult> run(const ScannerDefinition& definition,
                                            std::span<const std::string> symbols,
                                            const MarketDataStore& market,
                                            const FundamentalStore* fundamentals = nullptr,
                                            const OptionsData* options = nullptr,
                                            const RunOptions& runOptions = {});

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace vc::scanner
