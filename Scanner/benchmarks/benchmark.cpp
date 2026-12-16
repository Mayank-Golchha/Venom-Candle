// Venom Scanner — Performance Benchmarks
//
// Measures throughput (instruments/second), latency per scan, memory usage
// and thread-count scaling for realistic workloads.
//
// Build:  cmake --build build --target venom_scanner_benchmark
// Run:    build/venom_scanner_benchmark [--quick]
//
// Results are printed in a table format to stdout.

#include "venom/scanner/venom_scanner.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <string>
#include <vector>

using namespace vc::scanner;
using Clock = std::chrono::steady_clock;

// ─── helpers ─────────────────────────────────────────────────────────────────

static std::uint64_t elapsedNs(Clock::time_point t)
{
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - t).count());
}

static constexpr TimestampNs kDay    = 86'400'000'000'000LL;
static constexpr TimestampNs kStart  = 1'700'000'000'000'000'000LL;

// Build a market store with `instruments` instruments, each with `bars` daily
// candles.  Prices form a smooth sine-wave trend to make technical indicators
// produce realistic (finite) values.
static MarketDataStore buildMarket(int instruments, int bars)
{
    MarketDataStore store;
    store.reserve(static_cast<std::size_t>(instruments));

    for (int i = 0; i < instruments; ++i) {
        InstrumentInfo info;
        info.symbol   = "SYM" + std::to_string(i);
        info.name     = info.symbol;
        info.exchange = "NSE";
        info.sector   = (i % 10 == 0) ? "Banking" : "Technology";
        const InstrumentId id = store.addInstrument(std::move(info));

        std::vector<Candle> candles;
        candles.reserve(static_cast<std::size_t>(bars));
        double prev = 500.0 + i * 5.0;
        for (int b = 0; b < bars; ++b) {
            const double t     = static_cast<double>(b) * 0.1;
            const double close = prev + std::sin(t) * 10.0 + 0.5;
            Candle c;
            c.openTime    = kStart + static_cast<TimestampNs>(b) * kDay;
            c.open        = prev;
            c.high        = std::max(prev, close) + 2.0;
            c.low         = std::min(prev, close) - 2.0;
            c.close       = close;
            c.volume      = 1'000'000.0 + b * 1000.0 + i * 500.0;
            c.turnover    = close * c.volume;
            c.openInterest = (i % 5 == 0) ? static_cast<double>(10'000 + b * 100) : kNaN;
            candles.push_back(c);
            prev = close;
        }
        store.setSeries(id, Timeframe::Day1, std::move(candles));

        const auto series = store.series(id, Timeframe::Day1);
        MarketSnapshot snap;
        snap.timestamp = series.back().openTime + kDay / 2;
        snap.last      = series.back().close;
        snap.close     = series.back().close;
        snap.open      = series.back().open;
        snap.high      = series.back().high;
        snap.low       = series.back().low;
        snap.prevClose = series.size() > 1 ? series[series.size() - 2].close : kNaN;
        snap.volume    = series.back().volume;
        snap.turnover  = series.back().turnover;
        snap.vwap      = series.back().turnover / series.back().volume;
        snap.dayHigh   = series.back().high;
        snap.dayLow    = series.back().low;
        snap.bid       = snap.last - 0.05;
        snap.ask       = snap.last + 0.05;
        snap.bidQty    = 500.0;
        snap.askQty    = 500.0;
        store.setSnapshot(id, snap);
    }
    return store;
}

// Add fundamental data for half the instruments.
static FundamentalStore buildFundamentals(const MarketDataStore& market, int instruments)
{
    FundamentalStore fs;
    fs.resize(static_cast<std::size_t>(instruments));

    const TimestampNs avail = kStart - kDay * 10;

    auto add = [&](InstrumentId id, const char* metric, double value) {
        FundamentalValue fv;
        fv.metric                = metric;
        fv.value                 = value;
        fv.valid                 = true;
        fv.availabilityTimestamp = avail;
        fv.status                = DataStatus::Actual;
        fs.add(id, fv);
    };

    for (int i = 0; i < instruments; ++i) {
        const InstrumentId id = static_cast<InstrumentId>(i);
        add(id, "revenue",           5'000'000'000.0 + i * 10'000'000.0);
        add(id, "net_income",          500'000'000.0 + i *  1'000'000.0);
        add(id, "total_equity",      3'000'000'000.0 + i *  5'000'000.0);
        add(id, "total_debt",        1'000'000'000.0 + i *  2'000'000.0);
        add(id, "total_assets",      6'000'000'000.0 + i * 10'000'000.0);
        add(id, "ebit",                600'000'000.0 + i *  1'000'000.0);
        add(id, "operating_cash_flow", 450'000'000.0 + i *    900'000.0);
        add(id, "shares_outstanding",  100'000'000.0);
        add(id, "dps",                          10.0 + i * 0.1);
        add(id, "market_cap",        market.snapshot(id).last * 100'000'000.0);
    }
    return fs;
}

// ─── benchmark runner ─────────────────────────────────────────────────────────

struct BenchResult {
    std::string  label;
    int          instruments;
    int          threads;
    double       scanMs;         // wall time for one scan
    double       throughput;     // instruments / second
    std::size_t  matched;
};

// Run a scan `iters` times and return the median scan time.
static BenchResult bench(const std::string&        label,
                          int                       instruments,
                          int                       threads,
                          int                       bars,
                          const std::string&        filterText,
                          int                       iters = 5,
                          bool                      useFundamentals = false)
{
    MarketDataStore  market = buildMarket(instruments, bars);
    FundamentalStore fs;
    if (useFundamentals) fs = buildFundamentals(market, instruments);

    std::vector<InstrumentId> ids;
    ids.reserve(static_cast<std::size_t>(instruments));
    for (int i = 0; i < instruments; ++i)
        ids.push_back(static_cast<InstrumentId>(i));
    Universe universe("ALL", ids);

    ScannerConfig cfg;
    cfg.threadCount = static_cast<std::size_t>(threads);
    cfg.parallel    = threads > 1;
    cfg.chunkSize   = 64;
    Scanner scanner(cfg);

    auto def = ScannerDefinition::fromText(filterText, cfg, &scanner.indicators());
    if (!def) {
        std::cerr << "Compile error: " << def.error() << "\n";
        return {label, instruments, threads, 0, 0, 0};
    }

    std::vector<std::uint64_t> times;
    times.reserve(static_cast<std::size_t>(iters));

    std::size_t matched = 0;
    for (int i = 0; i < iters; ++i) {
        const auto t0 = Clock::now();
        auto result = scanner.run(def.value(), universe, market,
                                   useFundamentals ? &fs : nullptr, nullptr);
        const std::uint64_t ns = elapsedNs(t0);
        if (!result) {
            std::cerr << "Scan error: " << result.error() << "\n";
            break;
        }
        matched = result.value().stats.matched;
        times.push_back(ns);
    }

    std::sort(times.begin(), times.end());
    const double medianMs  = times.empty() ? 0.0
                                           : static_cast<double>(times[times.size() / 2]) / 1e6;
    const double throughput = medianMs > 0.0
                                ? static_cast<double>(instruments) / (medianMs / 1000.0)
                                : 0.0;

    return {label, instruments, threads, medianMs, throughput, matched};
}

static void printHeader()
{
    std::cout << "\n"
              << std::left << std::setw(38) << "Benchmark"
              << std::right
              << std::setw(8)  << "Instr"
              << std::setw(8)  << "Threads"
              << std::setw(12) << "Median(ms)"
              << std::setw(16) << "Throughput(/s)"
              << std::setw(10) << "Matched"
              << "\n"
              << std::string(92, '-') << "\n";
}

static void printRow(const BenchResult& r)
{
    std::cout << std::left << std::setw(38) << r.label
              << std::right
              << std::setw(8)  << r.instruments
              << std::setw(8)  << r.threads
              << std::setw(12) << std::fixed << std::setprecision(2) << r.scanMs
              << std::setw(16) << std::fixed << std::setprecision(0) << r.throughput
              << std::setw(10) << r.matched
              << "\n";
}

// ─── main ─────────────────────────────────────────────────────────────────────

int main(int argc, char** argv)
{
    bool quick = false;
    for (int i = 1; i < argc; ++i)
        if (std::string(argv[i]) == "--quick") quick = true;

    const int iters     = quick ? 2 : 5;
    const int bars      = quick ? 50 : 200;
    const int maxInstr  = quick ? 2000 : 10000;

    std::cout << "Venom Scanner — Performance Benchmarks\n";
    std::cout << "Build: C++20  Bars per instrument: " << bars
              << "  Iterations (median): " << iters << "\n";

    // ── 1. Simple price filter ─────────────────────────────────────────────
    printHeader();
    std::cout << "=== 1. Simple price filter: close > 100 ===\n";
    for (int n : {50, 500, 2000, maxInstr}) {
        auto r = bench("close > 100", n, 1, bars, "filter close > 100", iters);
        printRow(r);
    }

    // ── 2. Multiple technical indicators ──────────────────────────────────
    std::cout << "\n=== 2. Technical indicators: RSI + SMA + MACD ===\n";
    const std::string techFilter =
        "filter close > sma(20) and rsi(14) > 40 and rsi(14) < 70";
    for (int n : {50, 500, 2000, maxInstr}) {
        auto r = bench("RSI+SMA filter", n, 1, bars, techFilter, iters);
        printRow(r);
    }

    // ── 3. Complex indicator combination ──────────────────────────────────
    std::cout << "\n=== 3. Complex: RSI+MACD+ATR+BB+Volume ===\n";
    const std::string complexFilter =
        "filter rsi(14) < 70 "
        "and close > bb_middle(20) "
        "and atr(14) > 0 "
        "and volume > sma(volume, 20) * 1.5";
    for (int n : {50, 500, 2000}) {
        auto r = bench("Complex tech filter", n, 1, bars, complexFilter, iters);
        printRow(r);
    }

    // ── 4. Cross-sectional ranking ─────────────────────────────────────────
    std::cout << "\n=== 4. Cross-sectional: rank by RSI ===\n";
    const std::string crossFilter = "filter rank(rsi(14)) <= 10";
    for (int n : {50, 500, 2000}) {
        auto r = bench("rank(rsi(14)) <= 10", n, 1, bars, crossFilter, iters);
        printRow(r);
    }

    // ── 5. Fundamental filter ──────────────────────────────────────────────
    std::cout << "\n=== 5. Fundamental: ROE > 15 AND debt_to_equity < 1 ===\n";
    const std::string fundFilter =
        "filter fund(\"roe\") > 15 and fund(\"debt_to_equity\") < 1";
    for (int n : {50, 500, 2000}) {
        auto r = bench("ROE+D/E filter", n, 1, bars, fundFilter, iters, true);
        printRow(r);
    }

    // ── 6. Multithreading scaling ──────────────────────────────────────────
    if (!quick) {
        std::cout << "\n=== 6. Multithreading scaling: RSI+SMA, " << maxInstr
                  << " instruments ===\n";
        const int   n4    = maxInstr;
        for (int t : {1, 2, 4, 8}) {
            ScannerConfig cfg;
            cfg.threadCount = static_cast<std::size_t>(t);
            cfg.parallel    = t > 1;
            cfg.chunkSize   = 64;

            MarketDataStore market = buildMarket(n4, bars);
            std::vector<InstrumentId> ids;
            for (int i = 0; i < n4; ++i) ids.push_back(static_cast<InstrumentId>(i));
            Universe universe("ALL", ids);

            Scanner sc(cfg);
            auto def = ScannerDefinition::fromText(
                "filter close > sma(20) and rsi(14) > 40",
                cfg, &sc.indicators());
            if (!def) continue;

            std::vector<std::uint64_t> times;
            std::size_t matched = 0;
            for (int it = 0; it < iters; ++it) {
                auto t0 = Clock::now();
                auto res = sc.run(def.value(), universe, market);
                times.push_back(elapsedNs(t0));
                if (res) matched = res.value().stats.matched;
            }
            std::sort(times.begin(), times.end());
            const double ms = static_cast<double>(times[times.size() / 2]) / 1e6;
            BenchResult r{"RSI+SMA (" + std::to_string(t) + " threads)", n4, t, ms,
                           n4 / (ms / 1000.0), matched};
            printRow(r);
        }
    }

    // ── 7. Incremental scanner (data unchanged) ───────────────────────────
    std::cout << "\n=== 7. Incremental scanner: 0% dirty (all cached) ===\n";
    {
        const int n = std::min(2000, maxInstr);
        MarketDataStore market = buildMarket(n, bars);
        std::vector<InstrumentId> ids;
        for (int i = 0; i < n; ++i) ids.push_back(static_cast<InstrumentId>(i));
        Universe universe("ALL", ids);

        ScannerConfig cfg;
        cfg.parallel = true;
        IncrementalScanner inc(cfg);
        auto def = ScannerDefinition::fromText(
            "filter close > sma(20) and rsi(14) > 40",
            cfg, &inc.scanner().indicators());
        if (def) {
            // Warm-up pass.
            (void)inc.run(def.value(), universe, market);

            std::vector<std::uint64_t> times;
            std::size_t matched = 0;
            for (int it = 0; it < iters; ++it) {
                auto t0  = Clock::now();
                auto res = inc.run(def.value(), universe, market);
                times.push_back(elapsedNs(t0));
                if (res) matched = res.value().stats.matched;
            }
            std::sort(times.begin(), times.end());
            const double ms = static_cast<double>(times[times.size() / 2]) / 1e6;
            BenchResult r{"Incremental (0% dirty)", n, 1, ms,
                           n / (ms / 1000.0 + 1e-9), matched};
            printRow(r);
        }
    }

    // ── 8. High-volume intraday expression ────────────────────────────────
    std::cout << "\n=== 8. Volume surge: volume > avg_volume(20) * 2 ===\n";
    const std::string volFilter =
        "filter volume > sma(volume, 20) * 2 and close > open";
    for (int n : {50, 500, 2000}) {
        auto r = bench("Volume surge", n, 1, bars, volFilter, iters);
        printRow(r);
    }

    // ── 9. Composite score ─────────────────────────────────────────────────
    std::cout << "\n=== 9. Composite score: momentum + trend ===\n";
    const std::string scoreFilter =
        "filter close > 0\n"
        "score momentum = change_pct weight 2\n"
        "score trend    = sma(close, 5) > sma(close, 20) weight 1\n"
        "limit 10\n";
    for (int n : {50, 500, 2000}) {
        auto r = bench("Composite score top-10", n, 1, bars, scoreFilter, iters);
        printRow(r);
    }

    std::cout << "\nDone.\n";
    return 0;
}
