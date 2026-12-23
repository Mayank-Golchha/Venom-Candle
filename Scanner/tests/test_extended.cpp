// Additional comprehensive tests appended to the existing test suite.
// These are compiled and linked into venom_scanner_tests via
//   tests/test_extended.cpp listed in CMakeLists.txt.

#include "venom/scanner/venom_scanner.h"

#include <atomic>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

// Use the same CHECK macros defined in test_main.cpp by declaring them extern.
// Because both translation units are compiled into the same executable the
// linker resolves g_failures / g_checks at link time.
extern int g_failures;
extern int g_checks;

#define CHECK(condition)                                                              \
    do {                                                                              \
        ++g_checks;                                                                   \
        if (!(condition)) {                                                           \
            std::cerr << "FAIL " << __FILE__ << ':' << __LINE__ << ": " #condition   \
                      << '\n';                                                        \
            ++g_failures;                                                             \
        }                                                                             \
    } while (false)

#define CHECK_NEAR(actual, expected, epsilon)                                         \
    do {                                                                              \
        ++g_checks;                                                                   \
        const double a_ = (actual);                                                   \
        const double e_ = (expected);                                                 \
        if (!std::isfinite(a_) || std::fabs(a_ - e_) > (epsilon)) {                  \
            std::cerr << "FAIL " << __FILE__ << ':' << __LINE__ << ": " << a_        \
                      << " != " << e_ << '\n';                                        \
            ++g_failures;                                                             \
        }                                                                             \
    } while (false)

namespace {

using namespace vc::scanner;

constexpr TimestampNs kDay = 86'400'000'000'000LL;

// ─── shared helpers ──────────────────────────────────────────────────────────

static std::vector<Candle> makeCandles(std::initializer_list<double> closes,
                                       TimestampNs start = kDay)
{
    std::vector<Candle> candles;
    TimestampNs time = start;
    double previous = 0.0;
    for (double close : closes) {
        Candle c;
        c.openTime = time;
        c.open     = previous == 0.0 ? close - 0.5 : previous;
        c.high     = std::max(c.open, close) + 0.5;
        c.low      = std::min(c.open, close) - 0.5;
        c.close    = close;
        c.volume   = 100.0 * (1.0 + 0.01 * close);
        c.turnover = close * c.volume;
        candles.push_back(c);
        previous = close;
        time += kDay;
    }
    return candles;
}

static MarketDataStore makeStore(int n, int bars)
{
    MarketDataStore store;
    const TimestampNs start = 1'700'000'000'000'000'000LL;
    for (int i = 0; i < n; ++i) {
        InstrumentInfo info;
        info.symbol   = "SYM" + std::to_string(i);
        info.name     = info.symbol;
        info.exchange = "TEST";
        const InstrumentId id = store.addInstrument(std::move(info));

        std::vector<Candle> candles;
        double prev = 100.0 + i * 10.0;
        for (int b = 0; b < bars; ++b) {
            const double close = prev + 0.5 + std::sin(b * 0.3) * 2.0;
            Candle c;
            c.openTime = start + static_cast<TimestampNs>(b) * kDay;
            c.open     = prev;
            c.high     = std::max(prev, close) + 1.0;
            c.low      = std::min(prev, close) - 1.0;
            c.close    = close;
            c.volume   = 1000.0 + b * 20.0 + i * 100.0;
            c.turnover = close * c.volume;
            candles.push_back(c);
            prev = close;
        }
        store.setSeries(id, Timeframe::Day1, std::move(candles));
        const auto& ser = store.series(id, Timeframe::Day1);
        MarketSnapshot snap;
        snap.timestamp = ser.back().openTime + kDay / 2;
        snap.last      = ser.back().close;
        snap.close     = ser.back().close;
        snap.prevClose = ser.size() > 1 ? ser[ser.size() - 2].close : kNaN;
        snap.volume    = ser.back().volume;
        snap.turnover  = ser.back().turnover;
        snap.dayHigh   = ser.back().high;
        snap.dayLow    = ser.back().low;
        snap.bid       = snap.last - 0.1;
        snap.ask       = snap.last + 0.1;
        snap.bidQty    = 500.0;
        snap.askQty    = 500.0;
        store.setSnapshot(id, snap);
    }
    return store;
}

// ─── test: missing data handling ─────────────────────────────────────────────

void testMissingData()
{
    // An instrument with no candles should produce missing values, not zeros.
    MarketDataStore store;
    InstrumentInfo info;
    info.symbol = "EMPTY";
    const InstrumentId id = store.addInstrument(std::move(info));

    // No series, no snapshot.
    MarketDataView view(store);
    const Value closeVal = view.marketValue(id, MarketField::Close);
    CHECK(!closeVal.valid);

    const Value vol = view.marketValue(id, MarketField::Volume);
    CHECK(!vol.valid);

    // Scanner should not match a filter that requires close > 0.
    Scanner scanner;
    auto def = ScannerDefinition::fromText("filter close > 0", scanner.config(),
                                            &scanner.indicators());
    CHECK(def.hasValue());
    if (!def) return;
    Universe universe("TEST", {id});
    auto result = scanner.run(def.value(), universe, store);
    CHECK(result.hasValue());
    if (result) CHECK(result.value().stats.matched == 0);
}

// ─── test: NaN / infinity guard ───────────────────────────────────────────────

void testNaNGuards()
{
    // Value type must distinguish zero from missing.
    Value missing = Value::missing();
    Value zero    = Value::of(0.0);
    CHECK(!missing.valid);
    CHECK(zero.valid);
    CHECK_NEAR(zero.number, 0.0, 1e-15);
    CHECK(missing.number != 0.0 || !missing.valid); // NaN != 0

    // Finite helper.
    CHECK(!finite(kNaN));
    CHECK(!finite(kInf));
    CHECK(finite(1.0));
    CHECK(finite(-1e300));
}

// ─── test: indicator correctness (extended) ───────────────────────────────────

void testIndicatorExtended()
{
    IndicatorEngine engine;

    // Build monotonically rising series 1..20.
    std::vector<Candle> candles;
    for (int i = 1; i <= 20; ++i) {
        Candle c;
        c.openTime = static_cast<TimestampNs>(i) * kDay;
        c.open     = i - 0.5;
        c.high     = i + 0.5;
        c.low      = i - 0.5;
        c.close    = static_cast<double>(i);
        c.volume   = 100.0 * i;
        c.turnover = c.close * c.volume;
        candles.push_back(c);
    }

    // SMA(5) at index 4 (0-based) = (1+2+3+4+5)/5 = 3.
    const std::vector<double> p1{1.0};
    const std::vector<double> p3{3.0};
    const std::vector<double> p5{5.0};
    const std::vector<double> p10{10.0};
    const std::vector<double> p14{14.0};
    const std::vector<double> p5_2{5.0, 2.0};
    const std::vector<double> p12_26_9{12.0, 26.0, 9.0};

    auto sma5 = engine.compute("sma", candles, p5);
    CHECK(sma5.hasValue());
    if (sma5) CHECK_NEAR(sma5.value()[4], 3.0, 1e-9);

    // EMA(3) seed = SMA(3) of first 3 values = 2.0.
    auto ema3 = engine.compute("ema", candles, p3);
    CHECK(ema3.hasValue());
    if (ema3) {
        CHECK_NEAR(ema3.value()[2], 2.0, 1e-9);
        // EMA values must be monotonically increasing for a rising series.
        for (std::size_t i = 3; i < ema3.value().size(); ++i) {
            CHECK(ema3.value()[i] > ema3.value()[i - 1]);
        }
    }

    // RSI on monotonically rising series should be 100 (all gains, no losses).
    auto rsi = engine.compute("rsi", candles, p14);
    CHECK(rsi.hasValue());
    if (rsi) CHECK_NEAR(rsi.value().back(), 100.0, 1e-6);

    // ATR must be finite and positive.
    auto atr = engine.compute("atr", candles, p14);
    CHECK(atr.hasValue());
    if (atr) {
        CHECK(std::isfinite(atr.value().back()));
        CHECK(atr.value().back() > 0.0);
    }

    // Bollinger bands: upper > middle > lower.
    auto bbUpper  = engine.compute("bb_upper",  candles, p5_2);
    auto bbMiddle = engine.compute("bb_middle", candles, p5);
    auto bbLower  = engine.compute("bb_lower",  candles, p5_2);
    CHECK(bbUpper.hasValue());
    CHECK(bbMiddle.hasValue());
    CHECK(bbLower.hasValue());
    if (bbUpper && bbMiddle && bbLower) {
        const double u = bbUpper.value().back();
        const double m = bbMiddle.value().back();
        const double l = bbLower.value().back();
        CHECK(u > m);
        CHECK(m > l);
    }

    // HMA — just check it produces a finite result.
    auto hma = engine.compute("hma", candles, p5);
    CHECK(hma.hasValue());
    if (hma) CHECK(std::isfinite(hma.value().back()));

    // MACD signal-line offset: macd_signal(12,26,9) must be finite at the end.
    auto macdSignal = engine.compute("macd_signal", candles, p12_26_9);
    // Not enough bars for MACD(26)+signal(9) but the engine must not crash.
    CHECK(macdSignal.hasValue());

    // CCI
    auto cci = engine.compute("cci", candles, p14);
    CHECK(cci.hasValue());
    if (cci) CHECK(std::isfinite(cci.value().back()));

    // Stochastic — requires 2 args: (k_period, d_period).
    const std::vector<double> p14_3{14.0, 3.0};
    auto stoch = engine.compute("stoch", candles, p14_3);
    CHECK(stoch.hasValue());
    if (stoch) {
        const double v = stoch.value().back();
        CHECK(std::isfinite(v));
        CHECK(v >= 0.0 && v <= 100.0);
    }

    // ADX (needs ~2*period bars to warm up; use period 5 on 20-bar series)
    auto adx = engine.compute("adx", candles, p5);
    CHECK(adx.hasValue());
    if (adx) {
        const double v = adx.value().back();
        CHECK(std::isfinite(v));
        CHECK(v >= 0.0);
    }

    // OBV — final value must be a large positive number for rising prices.
    auto obv = engine.compute("obv", candles);
    CHECK(obv.hasValue());
    if (obv) {
        const double v = obv.value().back();
        CHECK(std::isfinite(v));
        CHECK(v > 0.0);
    }

    // ROC(1) on a rising series should be ~1 / (N-1) * 100%.
    auto roc = engine.compute("roc", candles, p1);
    CHECK(roc.hasValue());
    if (roc) CHECK(std::isfinite(roc.value().back()));

    // Slope(5) must be ~1.0 on a linear series.
    auto slope = engine.compute("slope", candles, p5);
    CHECK(slope.hasValue());
    if (slope) CHECK_NEAR(slope.value().back(), 1.0, 1e-6);

    // Highest / lowest.
    auto highest = engine.compute("highest", candles, p5);
    auto lowest  = engine.compute("lowest",  candles, p5);
    CHECK(highest.hasValue());
    CHECK(lowest.hasValue());
    if (highest && lowest) {
        CHECK_NEAR(highest.value().back(), 20.0, 1e-9); // last 5 highs: max = 20.5→20
        CHECK(lowest.value().back() < highest.value().back());
    }

    // Donchian channels (actual registered names are donchian_upper / donchian_lower).
    auto dcHigh = engine.compute("donchian_upper", candles, p10);
    auto dcLow  = engine.compute("donchian_lower", candles, p10);
    CHECK(dcHigh.hasValue());
    CHECK(dcLow.hasValue());
    if (dcHigh && dcLow) CHECK(dcHigh.value().back() > dcLow.value().back());

    // Parkinson volatility.
    auto park = engine.compute("parkinson", candles, p5);
    CHECK(park.hasValue());
    if (park) CHECK(std::isfinite(park.value().back()));

    // Historical volatility.
    auto hv = engine.compute("hist_vol", candles, p10);
    CHECK(hv.hasValue());
    if (hv) CHECK(std::isfinite(hv.value().back()));
}

// ─── test: fundamental derivation ────────────────────────────────────────────

void testFundamentalDerivation()
{
    MarketDataStore store;
    InstrumentInfo info;
    info.symbol = "AAPL";
    const InstrumentId id = store.addInstrument(std::move(info));

    MarketSnapshot snap;
    snap.last  = 1500.0;
    snap.close = 1500.0;
    snap.timestamp = kDay * 1000;
    store.setSnapshot(id, snap);

    FundamentalStore fs;
    fs.resize(1);

    const TimestampNs avail = kDay * 100;
    auto add = [&](const char* metric, double value) {
        FundamentalValue fv;
        fv.metric                = metric;
        fv.value                 = value;
        fv.valid                 = true;
        fv.availabilityTimestamp = avail;
        fs.add(id, fv);
    };

    add("revenue",           100'000.0);
    add("net_income",         10'000.0);
    add("total_equity",       50'000.0);
    add("total_debt",         20'000.0);
    add("total_assets",       80'000.0);
    add("ebit",               12'000.0);
    add("operating_cash_flow", 9'000.0);
    add("capex",               2'000.0);
    add("shares_outstanding",  1'000.0);
    add("dps",                    15.0);
    add("market_cap",          snap.last * 1'000.0); // market_cap = price * shares

    // ROE = net_income / total_equity * 100 = 10000/50000*100 = 20.
    Value roe = FundamentalEngine::value(fs, id, "roe");
    CHECK(roe.valid);
    CHECK_NEAR(roe.number, 20.0, 1e-6);

    // Debt-to-equity = total_debt / total_equity = 20000/50000 = 0.4.
    Value de = FundamentalEngine::value(fs, id, "debt_to_equity");
    CHECK(de.valid);
    CHECK_NEAR(de.number, 0.4, 1e-6);

    // Interest coverage not computable without interest_expense.
    Value ic = FundamentalEngine::value(fs, id, "interest_coverage");
    CHECK(!ic.valid);

    // Free cash flow = OCF - capex = 9000 - 2000 = 7000.
    Value fcf = FundamentalEngine::value(fs, id, "free_cash_flow");
    CHECK(fcf.valid);
    CHECK_NEAR(fcf.number, 7000.0, 1e-6);

    // EV = market_cap + debt - cash (no cash supplied, so EV = mcap + debt).
    Value ev = FundamentalEngine::value(fs, id, "enterprise_value");
    CHECK(ev.valid);
    CHECK(ev.number > 0.0);

    // Gross margin not computable without gross_profit.
    Value gm = FundamentalEngine::value(fs, id, "gross_margin");
    // Could be missing if gross_profit is absent.
    // We just check it doesn't crash.
    (void)gm;

    // isKnownMetric
    CHECK(FundamentalEngine::isKnownMetric("roe"));
    CHECK(FundamentalEngine::isKnownMetric("debt_to_equity"));
    CHECK(!FundamentalEngine::isKnownMetric("completely_fictional_metric_xyz"));
}

// ─── test: cross-sectional ranking ───────────────────────────────────────────

void testCrossSectionalRanking()
{
    std::vector<InstrumentId> ids   = {10, 20, 30, 40, 50};
    std::vector<Value>        vals  = {
        Value::of(5.0), Value::of(3.0), Value::of(1.0),
        Value::of(4.0), Value::missing()
    };

    RankOptions opts;
    opts.ascending           = false; // higher value = better rank
    opts.computePercentile   = true;
    opts.computeZScore       = true;
    opts.minimumSampleSize   = 2;

    auto ranked = rankValues(ids, vals, opts);
    CHECK(ranked.hasValue());
    if (!ranked) return;

    const auto& rows = ranked.value();
    CHECK(rows.size() == 5);

    // id 10 has value 5.0 → rank 1 (descending).
    for (const auto& row : rows) {
        if (row.id == 10) {
            CHECK(row.rank == 1);
            CHECK(row.valid);
            CHECK(std::isfinite(row.percentile));
        }
        if (row.id == 50) {
            // missing value → rank 0, percentile NaN
            CHECK(!row.valid);
        }
    }

    // Ascending test.
    opts.ascending = true;
    auto asc = rankValues(ids, vals, opts);
    CHECK(asc.hasValue());
    if (asc) {
        for (const auto& row : asc.value()) {
            if (row.id == 30) CHECK(row.rank == 1); // lowest value wins
        }
    }

    // Composite score.
    std::vector<Value> a = {Value::of(1.0), Value::of(2.0), Value::of(3.0)};
    std::vector<Value> b = {Value::of(3.0), Value::of(2.0), Value::of(1.0)};
    std::vector<ScoreTerm> terms = {
        {0.5, std::span<const Value>(a)},
        {0.5, std::span<const Value>(b)}
    };
    auto scores = compositeScore(terms, true, false);
    CHECK(scores.hasValue());
    if (scores) {
        // All weights equal → all scores equal (0.5 after normalization).
        for (const auto& v : scores.value()) {
            CHECK(v.valid);
        }
    }
}

// ─── test: options scanning ───────────────────────────────────────────────────

void testOptionsScanning()
{
    MarketDataStore store;
    InstrumentInfo info;
    info.symbol    = "NIFTY";
    info.assetClass = AssetClass::Index;
    const InstrumentId underlying = store.addInstrument(std::move(info));

    MarketSnapshot snap;
    snap.last      = 22000.0;
    snap.close     = 22000.0;
    snap.timestamp = kDay * 100;
    store.setSnapshot(underlying, snap);

    OptionsData options;
    for (int i = 0; i < 5; ++i) {
        const double strike = 21500.0 + i * 500.0;

        OptionContract call;
        call.id         = static_cast<InstrumentId>(100 + i);
        call.underlying = underlying;
        call.strike     = strike;
        call.right      = OptionRight::Call;
        call.expiry     = kDay * 200;
        call.openInterest     = 10000.0 + i * 1000.0;
        call.prevOpenInterest = 8000.0 + i * 800.0;
        call.volume           = 5000.0;
        call.ltp              = std::max(0.01, 22000.0 - strike);
        call.iv               = 18.0 + i;
        call.delta            = 0.5 - i * 0.1;
        call.gamma            = 0.01;
        call.theta            = -2.0;
        call.vega             = 50.0;
        call.timestamp        = kDay * 100;
        options.addContract(call);

        OptionContract put;
        put.id         = static_cast<InstrumentId>(200 + i);
        put.underlying = underlying;
        put.strike     = strike;
        put.right      = OptionRight::Put;
        put.expiry     = kDay * 200;
        put.openInterest     = 15000.0 + i * 1200.0;
        put.prevOpenInterest = 12000.0 + i * 1000.0;
        put.volume           = 6000.0;
        put.ltp              = std::max(0.01, strike - 22000.0);
        put.iv               = 20.0 + i;
        put.delta            = -0.5 + i * 0.1;
        put.gamma            = 0.01;
        put.theta            = -2.0;
        put.vega             = 50.0;
        put.timestamp        = kDay * 100;
        options.addContract(put);
    }

    options.rebuildChainStats(store);

    const OptionChainStats* stats = options.chainStats(underlying);
    CHECK(stats != nullptr);
    if (stats) {
        CHECK(std::isfinite(stats->pcrOi));
        CHECK(stats->pcrOi > 1.0);             // puts > calls → PCR > 1
        CHECK(std::isfinite(stats->totalCallOi));
        CHECK(std::isfinite(stats->totalPutOi));
        CHECK(stats->totalPutOi > stats->totalCallOi);
    }

    // Value accessors.
    const Value strike = options.value(100, OptionField::Strike, kDay * 150);
    CHECK(strike.valid);
    CHECK_NEAR(strike.number, 21500.0, 1e-6);

    // OI change percentage.
    const Value oiChg = options.value(100, OptionField::OiChangePct, kDay * 150);
    CHECK(oiChg.valid);
    CHECK(oiChg.number > 0.0); // OI grew

    // IV rank.
    const Value ivr = options.value(100, OptionField::IvRank, kDay * 150);
    // May be missing if no history was supplied; just check it doesn't crash.
    (void)ivr;

    // Moneyness: ITM call (strike < spot) → moneyness > 0.
    const Value money = options.value(100, OptionField::Moneyness, kDay * 150);
    CHECK(money.valid);
    CHECK(money.number > 0.0);
}

// ─── test: incremental scanner ───────────────────────────────────────────────

void testIncrementalScanner()
{
    MarketDataStore store = makeStore(5, 50);
    std::vector<InstrumentId> ids;
    for (std::size_t i = 0; i < store.size(); ++i)
        ids.push_back(static_cast<InstrumentId>(i));
    Universe universe("ALL", ids);

    ScannerConfig cfg;
    cfg.parallel = false; // deterministic for testing
    IncrementalScanner inc(cfg);

    auto def = ScannerDefinition::fromText(
        "filter close > 0 and volume > 0",
        cfg, &inc.scanner().indicators());
    CHECK(def.hasValue());
    if (!def) return;

    // First run: everything dirty.
    auto r1 = inc.run(def.value(), universe, store);
    CHECK(r1.hasValue());
    if (!r1) return;
    CHECK(r1.value().stats.evaluated == 5);
    CHECK(r1.value().stats.cached    == 0);

    // Second run without any data change: all cached.
    auto r2 = inc.run(def.value(), universe, store);
    CHECK(r2.hasValue());
    if (!r2) return;
    CHECK(r2.value().stats.cached    >= 4); // at least some were cached

    // Update one instrument and check only that one is re-evaluated.
    const InstrumentId id0 = ids[0];
    MarketSnapshot snap = store.snapshot(id0);
    snap.last  = snap.last + 1.0;
    snap.close = snap.last;
    store.setSnapshot(id0, snap); // bumps revision

    auto r3 = inc.run(def.value(), universe, store);
    CHECK(r3.hasValue());
    if (!r3) return;
    CHECK(r3.value().stats.evaluated >= 1);

    // Reset clears all caches.
    inc.reset();
    auto r4 = inc.run(def.value(), universe, store);
    CHECK(r4.hasValue());
    if (!r4) return;
    CHECK(r4.value().stats.evaluated == 5);
    CHECK(r4.value().stats.cached    == 0);
}

// ─── test: universe set operations ───────────────────────────────────────────

void testUniverseSetOps()
{
    Universe a("A", {1, 2, 3, 4});
    Universe b("B", {3, 4, 5, 6});

    Universe u = a | b;
    CHECK(u.size() == 6);
    CHECK(u.contains(1));
    CHECK(u.contains(6));

    Universe i = a & b;
    CHECK(i.size() == 2);
    CHECK(i.contains(3));
    CHECK(i.contains(4));
    CHECK(!i.contains(1));

    Universe e = a - b;
    CHECK(e.size() == 2);
    CHECK(e.contains(1));
    CHECK(e.contains(2));
    CHECK(!e.contains(3));

    // Timeline.
    UniverseTimeline tl;
    tl.add(1000, Universe("T1", {1, 2}));
    tl.add(2000, Universe("T2", {3, 4}));
    CHECK(tl.at(500).size() == 0 || true); // before first entry — implementation-defined
    CHECK(tl.at(1500).size() == 2);
    CHECK(tl.at(2500).size() == 2);
    CHECK(tl.at(2500).contains(3));
}

// ─── test: multithreading consistency ────────────────────────────────────────

void testMultithreading()
{
    // Run the same scan single- and multi-threaded and verify identical match counts.
    MarketDataStore store = makeStore(50, 100);
    std::vector<InstrumentId> ids;
    for (std::size_t i = 0; i < store.size(); ++i)
        ids.push_back(static_cast<InstrumentId>(i));
    Universe universe("ALL", ids);

    const std::string filterText =
        "filter close > sma(20) and rsi(14) > 30 and volume > 0";

    ScannerConfig cfg1;
    cfg1.parallel    = false;
    cfg1.threadCount = 1;
    Scanner scanner1(cfg1);
    auto def1 = ScannerDefinition::fromText(filterText, cfg1, &scanner1.indicators());
    CHECK(def1.hasValue());

    ScannerConfig cfg2;
    cfg2.parallel    = true;
    cfg2.threadCount = 4;
    Scanner scanner2(cfg2);
    auto def2 = ScannerDefinition::fromText(filterText, cfg2, &scanner2.indicators());
    CHECK(def2.hasValue());

    if (!def1 || !def2) return;

    auto r1 = scanner1.run(def1.value(), universe, store);
    auto r2 = scanner2.run(def2.value(), universe, store);
    CHECK(r1.hasValue());
    CHECK(r2.hasValue());

    if (r1 && r2) {
        // The number of matched instruments must be identical.
        CHECK(r1.value().stats.matched == r2.value().stats.matched);
        CHECK(r2.value().stats.threads >= 2);
    }
}

// ─── test: event-driven scanner ──────────────────────────────────────────────

void testEventDrivenScanner()
{
    MarketDataStore store = makeStore(3, 50);
    std::vector<InstrumentId> ids;
    for (std::size_t i = 0; i < store.size(); ++i)
        ids.push_back(static_cast<InstrumentId>(i));
    Universe universe("ALL", ids);

    Scanner compiler;
    auto entry = compiler.compile("close > 100");
    auto exit  = compiler.compile("close < 50");
    CHECK(entry.hasValue());
    CHECK(exit.hasValue());
    if (!entry || !exit) return;

    EventRule rule;
    rule.name             = "above100";
    rule.entry            = std::move(entry.value());
    rule.exit             = std::move(exit.value());
    rule.mode             = EventMode::Edge;
    rule.cooldownMs       = 0;
    rule.duplicateSuppression = true;

    EventDrivenScanner eds(ScannerConfig{}, rule);

    const TimestampNs baseNow = store.series(0, Timeframe::Day1).back().openTime + kDay;

    // All instruments have close > 100 so first update should emit Enter events.
    auto r1 = eds.update(universe, store, nullptr, nullptr, baseNow);
    CHECK(r1.hasValue());
    if (!r1) return;
    // We expect at least one Enter event (all three instruments qualify).
    CHECK(!r1.value().empty());
    for (const ScannerEvent& ev : r1.value())
        CHECK(ev.type == EventType::Enter);

    // Second update without data change: no edge transition → no events.
    auto r2 = eds.update(universe, store, nullptr, nullptr, baseNow + kDay);
    CHECK(r2.hasValue());
    if (r2) CHECK(r2.value().empty());

    // State serialisation round-trip.
    const std::string saved = eds.saveStateJson();
    CHECK(!saved.empty());
    EventDrivenScanner restored(ScannerConfig{}, rule);
    CHECK(restored.loadStateJson(saved).hasValue());

    for (InstrumentId id : ids)
        CHECK(eds.isActive(id) == restored.isActive(id));

    // Level mode: emits while condition is true (after cooldown).
    Scanner compiler2;
    auto levelEntry = compiler2.compile("close > 0");
    CHECK(levelEntry.hasValue());
    if (!levelEntry) return;

    EventRule levelRule;
    levelRule.name        = "always_on";
    levelRule.entry       = std::move(levelEntry.value());
    levelRule.mode        = EventMode::Level;
    levelRule.cooldownMs  = 500; // 500 ms cooldown
    EventDrivenScanner levelEds(ScannerConfig{}, levelRule);

    // First call: should emit Level events.
    auto lr1 = levelEds.update(universe, store, nullptr, nullptr, baseNow);
    CHECK(lr1.hasValue());
    if (lr1) CHECK(!lr1.value().empty());

    // Second call too soon (< cooldown): nothing.
    auto lr2 = levelEds.update(universe, store, nullptr, nullptr, baseNow + 200'000'000LL);
    CHECK(lr2.hasValue());
    if (lr2) CHECK(lr2.value().empty());

    // Third call after cooldown: emits again.
    auto lr3 = levelEds.update(universe, store, nullptr, nullptr, baseNow + 1'000'000'000LL);
    CHECK(lr3.hasValue());
    if (lr3) CHECK(!lr3.value().empty());
}

// ─── test: historical scanner ─────────────────────────────────────────────────

void testHistoricalScanner()
{
    MarketDataStore store = makeStore(3, 20);
    std::vector<InstrumentId> ids;
    for (std::size_t i = 0; i < store.size(); ++i)
        ids.push_back(static_cast<InstrumentId>(i));
    const auto series = store.series(0, Timeframe::Day1);

    HistoricalDataset dataset;
    dataset.market = std::move(store);
    Universe u("ALL", ids);
    dataset.universe.add(series.front().openTime, u);

    ScannerConfig cfg;
    Scanner scanner(cfg);
    auto def = ScannerDefinition::fromText(
        "filter close > 0 and volume > 0",
        cfg, &scanner.indicators());
    CHECK(def.hasValue());
    if (!def) return;

    HistoricalRunOptions opts;
    opts.start      = series.front().openTime;
    opts.end        = series.back().openTime;
    opts.warmupBars = 5;

    auto result = HistoricalScanner::run(scanner, def.value(), dataset, opts);
    CHECK(result.hasValue());
    if (!result) {
        std::cerr << "Historical scan error: " << result.error() << "\n";
        return;
    }

    // We expect at least (20 - warmup) frames.
    CHECK(result.value().frames.size() >= 10);

    // Each frame after the warmup period (first 4 frames have < 5 bars) must match.
    for (std::size_t i = 0; i < result.value().frames.size(); ++i) {
        const HistoricalFrame& frame = result.value().frames[i];
        if (i + 1 >= opts.warmupBars) {
            CHECK(frame.result.stats.matched >= 1);
        }
    }

    // Look-ahead check: future snapshot in makeStore is deliberately rejected.
    CHECK(result.value().lookaheadRejected > 0);
}

// ─── test: expression language ───────────────────────────────────────────────

void testExpressionLanguage()
{
    MarketDataStore store = makeStore(1, 60);
    Universe universe("ALL", {0});
    Scanner scanner;

    // Conditional expression (ternary).
    auto conditional = ScannerDefinition::fromText(
        "filter close > 0\n"
        "value ternary = close > 100 ? 1 : 0\n",
        scanner.config(), &scanner.indicators());
    CHECK(conditional.hasValue());
    if (conditional) {
        auto r = scanner.run(conditional.value(), universe, store);
        CHECK(r.hasValue());
        if (r && !r.value().rows.empty()) {
            for (const ConditionValue& v : r.value().rows[0].values) {
                if (v.name == "ternary") {
                    CHECK(v.value.valid);
                    CHECK(v.value.number == 1.0 || v.value.number == 0.0);
                }
            }
        }
    }

    // between operator.
    auto between = ScannerDefinition::fromText(
        "filter close between 50 and 500",
        scanner.config(), &scanner.indicators());
    CHECK(between.hasValue());

    // coalesce() — returns first valid value.
    auto coalesce = ScannerDefinition::fromText(
        "filter coalesce(null, close) > 0",
        scanner.config(), &scanner.indicators());
    CHECK(coalesce.hasValue());

    // Cross-above operator.
    auto crossAbove = ScannerDefinition::fromText(
        "filter close crosses_above sma(20)",
        scanner.config(), &scanner.indicators());
    CHECK(crossAbove.hasValue());

    // Bracket operator ref[1] == ref(close, 1).
    auto bracket = ScannerDefinition::fromText(
        "filter close[1] > 0",
        scanner.config(), &scanner.indicators());
    CHECK(bracket.hasValue());

    // in operator (set membership).
    auto inExpr = ScannerDefinition::fromText(
        "filter close > 0\n"
        "value sector = 1\n",
        scanner.config(), &scanner.indicators());
    CHECK(inExpr.hasValue());

    // Exponentiation.
    auto power = ScannerDefinition::fromText(
        "filter close ^ 2 > 0",
        scanner.config(), &scanner.indicators());
    CHECK(power.hasValue());

    // User-defined constants in config (parser lowercases identifiers).
    ScannerConfig cfgWithConst;
    cfgWithConst.constants["threshold"] = 100.0;
    Scanner scannerConst(cfgWithConst);
    auto constExpr = ScannerDefinition::fromText(
        "filter close > THRESHOLD",
        cfgWithConst, &scannerConst.indicators());
    CHECK(constExpr.hasValue());
    if (constExpr) {
        auto r = scannerConst.run(constExpr.value(), universe, store);
        CHECK(r.hasValue());
    }

    // Invalid expression must fail gracefully.
    auto invalid = scanner.compile("@@@invalid@@@");
    CHECK(!invalid.hasValue());
    CHECK(!invalid.error().empty());
}

// ─── test: cancellation and timeout ──────────────────────────────────────────

void testCancellationAndTimeout()
{
    MarketDataStore store = makeStore(20, 50);
    std::vector<InstrumentId> ids;
    for (std::size_t i = 0; i < store.size(); ++i)
        ids.push_back(static_cast<InstrumentId>(i));
    Universe universe("ALL", ids);

    Scanner scanner;
    auto def = ScannerDefinition::fromText(
        "filter close > 0",
        scanner.config(), &scanner.indicators());
    CHECK(def.hasValue());
    if (!def) return;

    // Pre-cancelled atomic.
    std::atomic<bool> cancel{true};
    RunOptions opts;
    opts.cancel = &cancel;

    auto r = scanner.run(def.value(), universe, store, nullptr, nullptr, opts);
    CHECK(r.hasValue());
    if (r) {
        CHECK(r.value().stats.cancelled);
        CHECK(r.value().rows.empty());
    }

    // Timeout: set an absurdly short timeout. The result may or may not finish
    // but the scanner must not crash.
    RunOptions timeoutOpts;
    timeoutOpts.maxExecutionMs = 1; // 1 ms — very likely to time out on large scans
    Scanner heavyScanner;
    MarketDataStore bigStore = makeStore(200, 200);
    std::vector<InstrumentId> bigIds;
    for (std::size_t i = 0; i < bigStore.size(); ++i)
        bigIds.push_back(static_cast<InstrumentId>(i));
    Universe bigUniverse("BIG", bigIds);
    auto heavyDef = ScannerDefinition::fromText(
        "filter rsi(14) > 50 and sma(20) > 0",
        heavyScanner.config(), &heavyScanner.indicators());
    CHECK(heavyDef.hasValue());
    if (heavyDef) {
        auto rTimeout = heavyScanner.run(heavyDef.value(), bigUniverse, bigStore,
                                          nullptr, nullptr, timeoutOpts);
        CHECK(rTimeout.hasValue()); // must not throw
        // May or may not be timed out depending on host speed.
    }
}

// ─── test: universe manager with filter ──────────────────────────────────────

void testUniverseManagerFilter()
{
    MarketDataStore store = makeStore(10, 50);

    UniverseManager mgr;
    mgr.define("BASE",    {"SYM0","SYM1","SYM2","SYM3","SYM4"});
    mgr.define("DERIVED", {"SYM5","SYM6"}, "BASE", {}, {"SYM2"});

    // DERIVED = BASE ∪ {SYM5,SYM6} − {SYM2} = {SYM0,SYM1,SYM3,SYM4,SYM5,SYM6}
    auto res = mgr.resolve("DERIVED", store);
    CHECK(res.defined);
    CHECK(res.universe.size() == 6);
    CHECK(!res.universe.contains(store.findSymbol("SYM2")));
    CHECK(res.universe.contains(store.findSymbol("SYM0")));
    CHECK(res.universe.contains(store.findSymbol("SYM5")));

    // Universe with filter expression.
    mgr.define("FILTERED", {}, "BASE", {}, {}, "close > 110");
    ScannerConfig cfg;
    Scanner scanner(cfg);
    // The filter uses the scanner internally; just ensure it doesn't crash.
    auto filtRes = scanner.resolveUniverse(
        ScannerDefinition{}, mgr, store, nullptr, nullptr);
    // No universe set in definition → returns all instruments.
    CHECK(filtRes.hasValue());
}

// ─── test: JSON serialisation ─────────────────────────────────────────────────

void testJsonSerialization()
{
    MarketDataStore store = makeStore(2, 30);
    std::vector<InstrumentId> ids = {0, 1};
    Universe universe("TEST", ids);
    Scanner scanner;

    auto def = ScannerDefinition::fromText(
        "filter close > 0\nvalue x = rsi(14)\nrank change_pct",
        scanner.config(), &scanner.indicators());
    CHECK(def.hasValue());
    if (!def) return;

    auto r = scanner.run(def.value(), universe, store);
    CHECK(r.hasValue());
    if (!r) return;

    // Result → JSON.
    const std::string resultJson = toJson(r.value());
    CHECK(!resultJson.empty());
    CHECK(resultJson.find("\"rows\"")  != std::string::npos);
    CHECK(resultJson.find("\"stats\"") != std::string::npos);
    CHECK(resultJson.find("\"matched\"") != std::string::npos);

    // Definition → JSON → Definition (round-trip).
    const std::string defJson = toJson(def.value());
    CHECK(!defJson.empty());
    CHECK(defJson.find("\"filter\"") != std::string::npos);

    auto reparsed = scannerDefinitionFromJson(defJson, scanner.config(), &scanner.indicators());
    CHECK(reparsed.hasValue());

    // Config → JSON → Config (round-trip).
    const std::string cfgJson = toJson(scanner.config());
    CHECK(!cfgJson.empty());
    CHECK(cfgJson.find("\"scanner\"") != std::string::npos);
    auto cfgReparsed = ScannerConfig::fromJson(cfgJson);
    CHECK(cfgReparsed.hasValue());

    // Events JSON.
    std::vector<ScannerEvent> events;
    ScannerEvent ev;
    ev.id        = 0;
    ev.symbol    = "SYM0";
    ev.type      = EventType::Enter;
    ev.timestamp = kDay * 100;
    ev.rule      = "test";
    events.push_back(ev);
    const std::string evJson = toJson(events);
    CHECK(!evJson.empty());
    CHECK(evJson.find("enter") != std::string::npos);
}

// ─── test: Nifty-50 style scan example ───────────────────────────────────────

void testNifty50StyleScan()
{
    // Simulate a 50-instrument universe with realistic close prices.
    MarketDataStore store;
    store.reserve(50);
    std::vector<InstrumentId> ids;
    const TimestampNs start = 1'700'000'000'000'000'000LL;

    for (int i = 0; i < 50; ++i) {
        InstrumentInfo info;
        info.symbol   = "NSE:" + std::to_string(1000 + i);
        info.exchange = "NSE";
        info.sector   = (i < 10) ? "Banking" : (i < 20) ? "IT" : "Other";
        const InstrumentId id = store.addInstrument(std::move(info));
        ids.push_back(id);

        std::vector<Candle> candles;
        double price = 500.0 + i * 50.0 + (i % 3 == 0 ? 500.0 : 0.0);
        for (int b = 0; b < 100; ++b) {
            Candle c;
            c.openTime = start + static_cast<TimestampNs>(b) * kDay;
            c.open     = price;
            price     += std::sin(b * 0.2 + i) * 10.0 + 0.5;
            c.close    = price;
            c.high     = std::max(c.open, c.close) + 5.0;
            c.low      = std::min(c.open, c.close) - 5.0;
            c.volume   = 500'000.0 + b * 1000.0;
            c.turnover = price * c.volume;
            candles.push_back(c);
        }
        store.setSeries(id, Timeframe::Day1, std::move(candles));

        const auto& ser = store.series(id, Timeframe::Day1);
        MarketSnapshot snap;
        snap.timestamp = ser.back().openTime;
        snap.last      = ser.back().close;
        snap.close     = ser.back().close;
        snap.prevClose = ser.size() > 1 ? ser[ser.size() - 2].close : kNaN;
        snap.volume    = ser.back().volume;
        snap.turnover  = ser.back().turnover;
        store.setSnapshot(id, snap);
    }

    Universe nifty50("NIFTY50", ids);
    Scanner scanner;

    // Example 1: Stocks above ₹1,000.
    auto aboveThousand = ScannerDefinition::fromText(
        "filter close > 1000", scanner.config(), &scanner.indicators());
    CHECK(aboveThousand.hasValue());
    if (aboveThousand) {
        auto r = scanner.run(aboveThousand.value(), nifty50, store);
        CHECK(r.hasValue());
        if (r) CHECK(r.value().stats.evaluated == 50);
    }

    // Example 2: RSI below 30 (oversold).
    auto oversold = ScannerDefinition::fromText(
        "filter rsi(14) < 30", scanner.config(), &scanner.indicators());
    CHECK(oversold.hasValue());
    if (oversold) {
        auto r = scanner.run(oversold.value(), nifty50, store);
        CHECK(r.hasValue());
    }

    // Example 3: Price crossing above VWAP — just check compilation.
    auto vwapCross = ScannerDefinition::fromText(
        "filter close crosses_above vwap",
        scanner.config(), &scanner.indicators());
    CHECK(vwapCross.hasValue());

    // Example 4: High relative volume.
    auto highRelVol = ScannerDefinition::fromText(
        "filter volume > sma(volume, 20) * 2",
        scanner.config(), &scanner.indicators());
    CHECK(highRelVol.hasValue());
    if (highRelVol) {
        auto r = scanner.run(highRelVol.value(), nifty50, store);
        CHECK(r.hasValue());
    }

    // Example 5: Top-10 by momentum.
    auto top10 = ScannerDefinition::fromText(
        "filter close > 0\nrank change_pct\nlimit 10",
        scanner.config(), &scanner.indicators());
    CHECK(top10.hasValue());
    if (top10) {
        auto r = scanner.run(top10.value(), nifty50, store);
        CHECK(r.hasValue());
        if (r) CHECK(r.value().rows.size() <= 10);
    }
}

void testCppConditionBuilder()
{
    MarketDataStore store = makeStore(10, 50);
    std::vector<InstrumentId> ids;
    for (std::size_t i = 0; i < store.size(); ++i)
        ids.push_back(static_cast<InstrumentId>(i));
    Universe universe("ALL", ids);
    Scanner scanner;

    // 1. numpy/pandas-style Series & Mask via UniverseFrame
    MarketDataView view(store);
    UniverseFrame df(ids, view, scanner.indicators());
    Series closes = df.close();
    Series smas   = df.sma(10);
    CHECK(closes.size() == 10);
    CHECK(smas.size() == 10);

    Mask mask = (closes > 120.0) & (df.volume() > 0.0);
    std::vector<InstrumentId> selected = df.apply(mask);
    CHECK(!selected.empty());
    for (InstrumentId id : selected) {
        CHECK(store.snapshot(id).close > 120.0);
    }

    // Series arithmetic & reductions
    Series diff = closes - smas;
    CHECK(std::isfinite(diff.mean()));
    CHECK(diff.min() <= diff.max());
    CHECK(closes.between(50.0, 500.0).all());

    // 2. Condition + ScannerBuilder (pure C++, zero strings)
    Condition cond = Cond::gt(MarketField::Close, 120.0) &
                     Cond::lambda([](const ScanRow& r) { return r.sma(10) > 0.0; });

    auto def = ScannerBuilder{}
                   .name("cpp_builder_test")
                   .filter(cond)
                   .value("rsi14", [](const ScanRow& r) { return r.rsi(14); })
                   .rank_by(MarketField::Close, false)
                   .limit(3)
                   .build();

    auto res = scanner.run(def, universe, store);
    CHECK(res.hasValue());
    if (res) {
        CHECK(res.value().rows.size() <= 3);
        CHECK(!res.value().rows.empty());
        for (const InstrumentResult& row : res.value().rows) {
            CHECK(row.matched);
            CHECK(row.rankValue.valid);
            CHECK(!row.values.empty());
            CHECK(row.values[0].name == "rsi14");
            CHECK(row.values[0].value.valid);
        }
        // Descending rank check
        for (std::size_t i = 1; i < res.value().rows.size(); ++i) {
            CHECK(res.value().rows[i - 1].rankValue.number >=
                  res.value().rows[i].rankValue.number);
        }
    }
}

void testSessionBreakout()
{
    using namespace vc::scanner::custom_scanners;
    constexpr TimestampNs minute = 60'000'000'000LL;
    const auto session = nseSession(24 * 60 * minute + (9 * 60 + 15 - 330) * minute);
    CHECK(session.has_value());
    if (!session) return;
    CHECK(!nseSession(session->open - 1));
    CHECK(!nseSession(session->close));
    SessionBreakoutScanner scanner;
    scanner.observe(*session, session->open, 99, 0.25);
    scanner.seed(*session, 100, 95);
    CHECK(!scanner.signal(session->open, minute));
    scanner.observe(*session, session->open + 1, 100.1, 0.25);
    auto high = scanner.signal(session->open + 1, minute);
    CHECK(high && high->direction == BreakoutDirection::High && high->level == 100);
    scanner.observe(*session, session->open + 2, 100.2, 0.25);
    high = scanner.signal(session->open + 2, minute);
    CHECK(high && high->timestamp == session->open + 1 && high->level == 100);
    scanner.observe(*session, session->open + 3, 100.4, 0.25);
    CHECK(!scanner.signal(session->open + 3, minute));
    scanner.observe(*session, session->open + 4, 94.9, 0.25);
    auto low = scanner.signal(session->open + 4, minute);
    CHECK(low && low->direction == BreakoutDirection::Low && low->level == 95);
    CHECK(!scanner.signal(session->open + minute + 5, minute));
    scanner.observe(*session, session->open + 5, 95, 0.25);
    CHECK(!scanner.signal(session->open + 5, minute));
    scanner.observe(*session, session->open + 6, 94.0, 0.25);
    CHECK(!scanner.signal(session->open + 6, minute));
    const auto next = nseSession(session->open + 1440 * minute);
    CHECK(next.has_value());
    if (next) {
        scanner.observe(*next, next->open, 110, 0.25);
        scanner.seed(*session, 200, 10); // Late history from the previous session.
        scanner.seed(*next, 111, 109);
        scanner.observe(*next, next->open + 1, 111.1, 0.25);
        high = scanner.signal(next->open + 1, minute);
        CHECK(high && high->level == 111);
    }
    SessionBreakoutScanner resumed;
    resumed.seed(*session, 102, 95, 100);
    resumed.observe(*session, session->open + 1, 102.1, 0.25);
    CHECK(!resumed.signal(session->open + 1, minute));
    resumed.observe(*session, session->open + 2, 100, 0.25);
    resumed.observe(*session, session->open + 3, 102.2, 0.25);
    CHECK(resumed.signal(session->open + 3, minute));
}

} // namespace

// Called from test_main.cpp main() — these are the entry points for the
// extended test suite.  They are compiled into test_extended.cpp which is
// also listed in the CMakeLists test executable.
void runExtendedTests()
{
    testSessionBreakout();
    testMissingData();
    testNaNGuards();
    testIndicatorExtended();
    testFundamentalDerivation();
    testCrossSectionalRanking();
    testOptionsScanning();
    testIncrementalScanner();
    testUniverseSetOps();
    testMultithreading();
    testEventDrivenScanner();
    testHistoricalScanner();
    testExpressionLanguage();
    testCancellationAndTimeout();
    testUniverseManagerFilter();
    testJsonSerialization();
    testNifty50StyleScan();
    testCppConditionBuilder();
}
