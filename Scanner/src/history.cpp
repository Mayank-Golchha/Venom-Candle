#include "venom/scanner/history.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace vc::scanner {
namespace {

std::uint64_t elapsedNs(std::chrono::steady_clock::time_point start)
{
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - start)
            .count());
}

std::vector<TimestampNs> collectTimestamps(const HistoricalDataset& dataset,
                                           Timeframe timeframe,
                                           const HistoricalRunOptions& options)
{
    std::vector<TimestampNs> timestamps;
    for (std::size_t i = 0; i < dataset.market.size(); ++i) {
        const InstrumentId id = static_cast<InstrumentId>(i);
        for (const Candle& candle : dataset.market.series(id, timeframe)) {
            if (candle.openTime != kNoTimestamp) timestamps.push_back(candle.openTime);
        }
    }

    if (timestamps.empty()) {
        for (const auto& [timestamp, universe] : dataset.universe.entries()) {
            (void)universe;
            if (timestamp != kNoTimestamp) timestamps.push_back(timestamp);
        }
    }

    if (timestamps.empty()) {
        for (std::size_t i = 0; i < dataset.market.size(); ++i) {
            const InstrumentId id = static_cast<InstrumentId>(i);
            const TimestampNs timestamp = dataset.market.snapshot(id).timestamp;
            if (timestamp != kNoTimestamp) timestamps.push_back(timestamp);
        }
    }

    std::sort(timestamps.begin(), timestamps.end());
    timestamps.erase(std::unique(timestamps.begin(), timestamps.end()), timestamps.end());

    if (options.start != kNoTimestamp) {
        timestamps.erase(std::remove_if(timestamps.begin(), timestamps.end(),
                                        [&](TimestampNs value) { return value < options.start; }),
                         timestamps.end());
    }
    if (options.end != kNoTimestamp) {
        timestamps.erase(std::remove_if(timestamps.begin(), timestamps.end(),
                                        [&](TimestampNs value) { return value > options.end; }),
                         timestamps.end());
    }

    if (options.step > 0) {
        std::vector<TimestampNs> sampled;
        TimestampNs next = 0;
        for (TimestampNs timestamp : timestamps) {
            if (sampled.empty() || timestamp >= next) {
                sampled.push_back(timestamp);
                next = timestamp + options.step;
            }
        }
        timestamps = std::move(sampled);
    }

    if (options.maxFrames != 0 && timestamps.size() > options.maxFrames) {
        timestamps.resize(options.maxFrames);
    }
    return timestamps;
}

} // namespace

Result<HistoricalScanResult> HistoricalScanner::run(Scanner& scanner,
                                                     const ScannerDefinition& definition,
                                                     const HistoricalDataset& dataset,
                                                     const HistoricalRunOptions& options)
{
    const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    const ScannerConfig& config = scanner.config();
    const Timeframe timeframe = config.primaryTimeframe;
    const std::size_t warmup = options.warmupBars != 0 ? options.warmupBars : config.warmupBars;

    HistoricalScanResult result;
    const std::vector<TimestampNs> timestamps = collectTimestamps(dataset, timeframe, options);
    if (timestamps.empty()) {
        result.diagnostics.push_back("historical scan found no timestamps in the supplied data");
        result.elapsedNs = elapsedNs(start);
        return result;
    }

    result.frames.reserve(timestamps.size());

    for (TimestampNs timestamp : timestamps) {
        if (options.maxExecutionMs != 0) {
            const std::uint64_t ms = static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - start)
                    .count());
            if (ms >= options.maxExecutionMs) {
                result.diagnostics.push_back("historical scan stopped at the execution time limit");
                break;
            }
        }

        Universe universe;
        if (!dataset.universe.empty()) {
            universe = dataset.universe.at(timestamp);
        } else {
            std::vector<InstrumentId> ids;
            ids.reserve(dataset.market.size());
            for (std::size_t i = 0; i < dataset.market.size(); ++i) {
                ids.push_back(static_cast<InstrumentId>(i));
            }
            universe = Universe("ALL", std::move(ids));
        }

        MarketDataView view(dataset.market, timestamp, warmup, timeframe);
        RunOptions runOptions;
        runOptions.asOf = timestamp;
        runOptions.warmupBars = warmup;
        runOptions.maxExecutionMs = options.maxExecutionMs;
        runOptions.includeValues = options.includeValues;
        runOptions.parallel = config.parallel;

        auto scanned = scanner.run(definition, universe, view, &dataset.fundamentals,
                                   &dataset.options, runOptions);
        if (!scanned) {
            result.diagnostics.push_back("frame " + std::to_string(timestamp) + ": " +
                                         scanned.error());
            result.elapsedNs = elapsedNs(start);
            return result;
        }

        // Count data that was deliberately hidden from this frame. This is a
        // useful audit signal: it proves the view did not consume future data.
        for (InstrumentId id : universe.ids()) {
            if (dataset.market.snapshot(id).timestamp > timestamp) ++result.lookaheadRejected;
        }
        for (const OptionContract& contract : dataset.options.contracts()) {
            if (contract.timestamp > timestamp) ++result.lookaheadRejected;
        }

        HistoricalFrame frame;
        frame.timestamp = timestamp;
        frame.result = std::move(scanned.value());
        result.frames.push_back(std::move(frame));
        ++result.timestampsEvaluated;
    }

    result.elapsedNs = elapsedNs(start);
    return result;
}

} // namespace vc::scanner
