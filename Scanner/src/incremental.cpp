#include "venom/scanner/incremental.h"

#include <algorithm>
#include <chrono>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace vc::scanner {
namespace {
using Clock = std::chrono::steady_clock;

std::uint64_t elapsedNs(const Clock::time_point& start) noexcept
{
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count());
}
} // namespace

struct IncrementalScanner::Impl {
    Scanner scanner;

    // Per-instrument revision at the last run.
    std::unordered_map<InstrumentId, std::uint64_t> lastRevision;

    // Cached instrument results.
    std::unordered_map<InstrumentId, InstrumentResult> cache;

    explicit Impl(ScannerConfig config) : scanner(std::move(config)) {}
};

IncrementalScanner::IncrementalScanner(ScannerConfig config)
    : m_impl(std::make_unique<Impl>(std::move(config)))
{}

IncrementalScanner::~IncrementalScanner() = default;

Scanner& IncrementalScanner::scanner() noexcept
{
    return m_impl->scanner;
}

const Scanner& IncrementalScanner::scanner() const noexcept
{
    return m_impl->scanner;
}

void IncrementalScanner::reset()
{
    m_impl->lastRevision.clear();
    m_impl->cache.clear();
}

Result<IncrementalResult> IncrementalScanner::run(
    const ScannerDefinition&      definition,
    const Universe&               universe,
    const MarketDataStore&        market,
    const FundamentalStore*       fundamentals,
    const OptionsData*            options,
    std::span<const InstrumentId> callerChanged,
    const RunOptions&             runOptions)
{
    const auto start = Clock::now();

    // Build the set of instruments that need re-evaluation.
    std::unordered_set<InstrumentId> dirty;

    for (InstrumentId id : callerChanged) {
        dirty.insert(id);
    }

    for (InstrumentId id : universe.ids()) {
        const std::uint64_t rev = market.instrumentRevision(id);
        auto it = m_impl->lastRevision.find(id);
        if (it == m_impl->lastRevision.end() || it->second != rev) {
            dirty.insert(id);
        }
    }

    // Separate unchanged instruments that have a cached result.
    Universe dirtyUniverse("DIRTY", {});
    std::vector<InstrumentResult> reused;

    for (InstrumentId id : universe.ids()) {
        if (dirty.count(id)) {
            dirtyUniverse.add(id);
        } else {
            auto cit = m_impl->cache.find(id);
            if (cit != m_impl->cache.end()) {
                reused.push_back(cit->second);
            } else {
                // No cache: evaluate unconditionally.
                dirtyUniverse.add(id);
            }
        }
    }

    // Run the scanner only on dirty instruments.
    std::vector<InstrumentResult> fresh;
    std::vector<std::string>      diagnostics;

    if (!dirtyUniverse.empty()) {
        auto scanResult =
            m_impl->scanner.run(definition, dirtyUniverse, market, fundamentals, options, runOptions);
        if (!scanResult) return scanResult.error();

        diagnostics = std::move(scanResult.value().diagnostics);

        for (InstrumentResult& row : scanResult.value().rows) {
            const InstrumentId id = row.id;
            m_impl->cache[id]        = row;
            m_impl->lastRevision[id] = market.instrumentRevision(id);
            fresh.push_back(std::move(row));
        }
    }

    // Also update revisions for cached instruments.
    for (const InstrumentResult& row : reused) {
        m_impl->lastRevision[row.id] = market.instrumentRevision(row.id);
    }

    // Merge and collect matched results.
    IncrementalStats stats;
    stats.universeSize = universe.size();
    stats.evaluated    = dirtyUniverse.size();
    stats.cached       = reused.size();

    IncrementalResult result;
    result.diagnostics = std::move(diagnostics);
    result.timestamp   = runOptions.asOf;

    // Return all matched instruments, maintaining universe order.
    std::unordered_map<InstrumentId, const InstrumentResult*> byId;
    for (const InstrumentResult& r : fresh)  byId[r.id] = &r;
    for (const InstrumentResult& r : reused) byId[r.id] = &r;

    for (InstrumentId id : universe.ids()) {
        auto it = byId.find(id);
        if (it == byId.end()) continue;
        const InstrumentResult& r = *it->second;
        if (r.matched || runOptions.returnAll) {
            result.rows.push_back(r);
            if (r.matched) ++stats.matched;
        }
    }

    stats.returned  = result.rows.size();
    stats.totalNs   = elapsedNs(start);
    result.stats    = stats;
    return result;
}

} // namespace vc::scanner
