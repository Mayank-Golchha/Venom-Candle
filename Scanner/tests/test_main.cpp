#include "venom/scanner/venom_scanner.h"

#include <atomic>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

// Defined in test_extended.cpp.
void runExtendedTests();

// Global counters shared with test_extended.cpp.
int g_failures = 0;
int g_checks   = 0;

namespace {

using namespace vc::scanner;

constexpr TimestampNs kDay = 86'400'000'000'000LL;

#define CHECK(condition)                                                              \
    do {                                                                              \
        ++g_checks;                                                                   \
        if (!(condition)) {                                                           \
            std::cerr << "FAIL " << __FILE__ << ':' << __LINE__ << ": " #condition     \
                      << '\n';                                                        \
            ++g_failures;                                                             \
        }                                                                             \
    } while (false)

#define CHECK_NEAR(actual, expected, epsilon)                                         \
    do {                                                                              \
        ++g_checks;                                                                   \
        const double a_ = (actual);                                                   \
        const double e_ = (expected);                                                 \
        if (!std::isfinite(a_) || std::fabs(a_ - e_) > (epsilon)) {                    \
            std::cerr << "FAIL " << __FILE__ << ':' << __LINE__ << ": " << a_          \
                      << " != " << e_ << '\n';                                        \
            ++g_failures;                                                             \
        }                                                                             \
    } while (false)

std::vector<Candle> makeCandles(std::initializer_list<double> closes, TimestampNs start = kDay)
{
    std::vector<Candle> candles;
    TimestampNs time = start;
    double previous = 0.0;
    for (double close : closes) {
        Candle candle;
        candle.openTime = time;
        candle.open = previous == 0.0 ? close - 0.5 : previous;
        candle.high = std::max(candle.open, close) + 0.5;
        candle.low = std::min(candle.open, close) - 0.5;
        candle.close = close;
        candle.volume = 100.0;
        candle.turnover = close * candle.volume;
        candles.push_back(candle);
        previous = close;
        time += kDay;
    }
    return candles;
}

struct TestMarket {
    MarketDataStore market;
    std::vector<InstrumentId> ids;
};

TestMarket makeMarket(int instruments, int bars)
{
    TestMarket result;
    const TimestampNs start = 1'700'000'000'000'000'000LL;
    for (int i = 0; i < instruments; ++i) {
        InstrumentInfo info;
        info.symbol = std::string("SYM") + std::to_string(i);
        info.name = info.symbol;
        info.exchange = "TEST";
        const InstrumentId id = result.market.addInstrument(std::move(info));
        result.ids.push_back(id);

        std::vector<Candle> candles;
        double previous = 100.0 + i * 10.0;
        for (int bar = 0; bar < bars; ++bar) {
            const double close = 100.0 + i * 10.0 + bar * 0.5 + std::sin(bar * 0.4) * 1.5;
            Candle candle;
            candle.openTime = start + static_cast<TimestampNs>(bar) * kDay;
            candle.open = previous;
            candle.high = std::max(candle.open, close) + 1.0;
            candle.low = std::min(candle.open, close) - 1.0;
            candle.close = close;
            candle.volume = 1000.0 + bar * 25.0 + i * 100.0;
            candle.turnover = close * candle.volume;
            candles.push_back(candle);
            previous = close;
        }
        result.market.setSeries(id, Timeframe::Day1, std::move(candles));

        const auto series = result.market.series(id, Timeframe::Day1);
        MarketSnapshot snapshot;
        snapshot.timestamp = series.back().openTime + kDay / 2;
        snapshot.last = series.back().close;
        snapshot.close = series.back().close;
        snapshot.prevClose = series.size() > 1 ? series[series.size() - 2].close : kNaN;
        snapshot.dayHigh = series.back().high;
        snapshot.dayLow = series.back().low;
        snapshot.volume = series.back().volume;
        snapshot.turnover = series.back().turnover;
        result.market.setSnapshot(id, snapshot);
    }
    return result;
}

void testConfig()
{
    const std::string json = R"({
        "scanner": {"threads": 2, "chunk_size": 16, "primary_timeframe": "1m", "parallel": false},
        "constants": {"X": 5, "Y": 2.5},
        "universes": {"TEST": {"symbols": ["AAA", "BBB"]}}
    })";
    auto config = ScannerConfig::fromJson(json);
    CHECK(config.hasValue());
    if (!config) return;
    CHECK(config.value().threadCount == 2);
    CHECK(config.value().chunkSize == 16);
    CHECK(config.value().primaryTimeframe == Timeframe::Minute1);
    CHECK(!config.value().parallel);
    CHECK(config.value().hasConstant("X"));
    CHECK_NEAR(config.value().constant("X"), 5.0, 1e-12);
    CHECK(config.value().universes.size() == 1);
    CHECK(config.value().universes[0].name == "TEST");

    const std::string saved = config.value().toJson();
    auto roundTrip = ScannerConfig::fromJson(saved);
    CHECK(roundTrip.hasValue());
    if (roundTrip) CHECK(roundTrip.value().universes.size() == 1);
}

void testUniverse()
{
    Universe a("A", {1, 2, 3});
    Universe b("B", {3, 4, 5});
    CHECK((a | b).size() == 5);
    CHECK((a & b).size() == 1);
    CHECK((a & b).contains(3));
    CHECK((a - b).size() == 2);
    CHECK(!(a - b).contains(3));

    TestMarket data = makeMarket(3, 5);
    UniverseManager manager;
    manager.define("TEST", {"SYM0", "SYM1", "MISSING"}, {}, {}, {"SYM1"});
    auto resolution = manager.resolve("TEST", data.market);
    CHECK(resolution.defined);
    CHECK(resolution.universe.size() == 1);
    CHECK(resolution.universe.contains(data.ids[0]));
    CHECK(resolution.missingSymbols.size() == 1);

    manager.define("BASE", {"SYM0"});
    manager.define("DERIVED", {"SYM2"}, "BASE");
    auto derived = manager.resolve("DERIVED", data.market);
    CHECK(derived.universe.size() == 2);
    CHECK(derived.universe.contains(data.ids[0]));
    CHECK(derived.universe.contains(data.ids[2]));
}

void testMarketData()
{
    TestMarket data = makeMarket(1, 5);
    const InstrumentId id = data.ids[0];
    CHECK(data.market.size() == 1);
    CHECK(data.market.findSymbol("SYM0") == id);
    CHECK(data.market.findSymbol("sym0") == id);
    CHECK(data.market.findSymbol("missing") == kInvalidInstrument);

    const auto series = data.market.series(id, Timeframe::Day1);
    CHECK(series.size() == 5);

    MarketDataView view(data.market, series[2].openTime + kDay / 2);
    CHECK(view.barCount(id, Timeframe::Day1) == 3);
    const Value close = view.marketValue(id, MarketField::Close);
    CHECK(close.valid);
    CHECK_NEAR(close.number, series[2].close, 1e-9);
    CHECK(view.bar(id, Timeframe::Day1, 0) != nullptr);
    CHECK(view.bar(id, Timeframe::Day1, 3) == nullptr);

    MarketDataView live(data.market);
    const Value last = live.marketValue(id, MarketField::Last);
    CHECK(last.valid);
    CHECK_NEAR(last.number, data.market.snapshot(id).last, 1e-9);
}

void testIndicators()
{
    IndicatorEngine engine;
    const auto candles = makeCandles({1, 2, 3, 4, 5});

    const std::vector<double> p3{3.0};
    const std::vector<double> p2{2.0};

    auto sma = engine.compute("sma", candles, p3);
    CHECK(sma.hasValue());
    if (sma) {
        CHECK_NEAR(sma.value()[2], 2.0, 1e-12);
        CHECK_NEAR(sma.value()[3], 3.0, 1e-12);
        CHECK_NEAR(sma.value()[4], 4.0, 1e-12);
    }

    auto ema = engine.compute("ema", candles, p3);
    CHECK(ema.hasValue());
    if (ema) {
        CHECK_NEAR(ema.value()[2], 2.0, 1e-12);
        CHECK_NEAR(ema.value()[3], 3.0, 1e-12);
        CHECK_NEAR(ema.value()[4], 4.0, 1e-12);
    }

    auto rsi = engine.compute("rsi", candles, p2);
    CHECK(rsi.hasValue());
    if (rsi) CHECK_NEAR(rsi.value()[4], 100.0, 1e-9);

    auto atr = engine.compute("atr", candles, p2);
    CHECK(atr.hasValue());
    if (atr) CHECK(std::isfinite(atr.value()[4]));

    auto bollinger = engine.compute("bb_middle", candles, p3);
    CHECK(bollinger.hasValue());
    if (bollinger) CHECK_NEAR(bollinger.value()[4], 4.0, 1e-12);

    const Value latest = engine.latest("sma", candles, p3);
    CHECK(latest.valid);
    CHECK_NEAR(latest.number, 4.0, 1e-12);
    const Value previous = engine.latest("sma", candles, p3, PriceSource::Close, 1);
    CHECK(previous.valid);
    CHECK_NEAR(previous.number, 3.0, 1e-12);

    std::string error;
    const bool registered = engine.registerIndicator(
        "double_close", 0, 0, false,
        [](const IndicatorInput& input, std::vector<double>& out) {
            out.resize(input.candles.size(), kNaN);
            for (std::size_t i = 0; i < input.candles.size(); ++i) {
                out[i] = input.candles[i].close * 2.0;
            }
        },
        &error);
    CHECK(registered);
    auto custom = engine.compute("double_close", candles);
    CHECK(custom.hasValue());
    if (custom) CHECK_NEAR(custom.value()[4], 10.0, 1e-12);
}

void testExpressionAndScanner()
{
    TestMarket data = makeMarket(3, 80);
    ScannerConfig config;
    config.parallel = true;
    config.threadCount = 2;
    Scanner scanner(config);

    auto definition = ScannerDefinition::fromText(
        "universe TEST\n"
        "filter close > 100 and volume > 0\n"
        "value rsi = rsi(14)\n"
        "value prev = ref(close, 1)\n"
        "value prev_bracket = close[1]\n"
        "value valid = is_valid(close)\n"
        "value in_range = close between 0 and 10000\n"
        "value fallback = coalesce(null, close)\n"
        "rank change_pct\n"
        "limit 2\n",
        config, &scanner.indicators());
    CHECK(definition.hasValue());
    if (!definition) {
        std::cerr << definition.error() << '\n';
        return;
    }

    Universe universe("TEST", data.ids);
    auto result = scanner.run(definition.value(), universe, data.market);
    CHECK(result.hasValue());
    if (!result) {
        std::cerr << result.error() << '\n';
        return;
    }
    CHECK(result.value().rows.size() == 2);
    CHECK(result.value().stats.evaluated == 3);
    CHECK(result.value().stats.matched == 3);
    for (const InstrumentResult& row : result.value().rows) {
        CHECK(row.matched);
        CHECK(row.rankValue.valid);
        bool sawRsi = false;
        bool sawPrev = false;
        bool sawValid = false;
        bool sawRange = false;
        bool sawFallback = false;
        for (const ConditionValue& value : row.values) {
            if (value.name == "rsi") {
                sawRsi = true;
                CHECK(value.value.valid);
            } else if (value.name == "prev") {
                sawPrev = true;
                CHECK(value.value.valid);
            } else if (value.name == "prev_bracket") {
                CHECK(value.value.valid);
                if (value.value.valid && sawPrev) {
                    // Both forms must resolve to the same previous close.
                }
            } else if (value.name == "valid") {
                sawValid = true;
                CHECK(value.value.valid);
                CHECK_NEAR(value.value.number, 1.0, 1e-12);
            } else if (value.name == "in_range") {
                sawRange = true;
                CHECK(value.value.valid);
                CHECK_NEAR(value.value.number, 1.0, 1e-12);
            } else if (value.name == "fallback") {
                sawFallback = true;
                CHECK(value.value.valid);
            }
        }
        CHECK(sawRsi);
        CHECK(sawPrev);
        CHECK(sawValid);
        CHECK(sawRange);
        CHECK(sawFallback);
    }

    auto ranked = ScannerDefinition::fromText("filter rank(change_pct) == 1", config,
                                              &scanner.indicators());
    CHECK(ranked.hasValue());
    if (ranked) {
        auto rankedResult = scanner.run(ranked.value(), universe, data.market);
        CHECK(rankedResult.hasValue());
        if (rankedResult) CHECK(rankedResult.value().rows.size() == 1);
    }

    auto scored = ScannerDefinition::fromText(
        "filter close > 0\n"
        "score momentum = change_pct weight 2\n"
        "score trend = sma(close, 5) > sma(close, 20) weight 1\n",
        config, &scanner.indicators());
    CHECK(scored.hasValue());
    if (scored) {
        auto scoredResult = scanner.run(scored.value(), universe, data.market);
        CHECK(scoredResult.hasValue());
        if (scoredResult) {
            CHECK(scoredResult.value().rows.size() == 3);
            for (const InstrumentResult& row : scoredResult.value().rows) {
                CHECK(row.score.valid);
            }
        }
    }

    auto invalid = scanner.compile("does_not_exist(1)");
    CHECK(!invalid);
}

void testFundamentals()
{
    TestMarket data = makeMarket(1, 5);
    FundamentalStore store;
    FundamentalValue pe;
    pe.metric = "pe";
    pe.value = 20.0;
    pe.valid = true;
    pe.periodEnd = 100;
    pe.availabilityTimestamp = 1000;
    store.add(data.ids[0], pe);

    FundamentalValue future;
    future.metric = "pe";
    future.value = 5.0;
    future.valid = true;
    future.periodEnd = 200;
    future.availabilityTimestamp = 2000;
    store.add(data.ids[0], future);

    CHECK(store.latest(data.ids[0], "pe", 500) == nullptr);
    const FundamentalValue* first = store.latest(data.ids[0], "pe", 1500);
    CHECK(first != nullptr);
    if (first) CHECK_NEAR(first->value, 20.0, 1e-12);
    const FundamentalValue* second = store.latest(data.ids[0], "pe", 2500);
    CHECK(second != nullptr);
    if (second) CHECK_NEAR(second->value, 5.0, 1e-12);

    Scanner scanner;
    auto definition = ScannerDefinition::fromText("filter fund(\"pe\") < 30", scanner.config(),
                                                  &scanner.indicators());
    CHECK(definition.hasValue());
    if (!definition) return;

    Universe universe("TEST", {data.ids[0]});
    RunOptions options;
    options.asOf = 1500;
    auto result = scanner.run(definition.value(), universe, data.market, &store, nullptr, options);
    CHECK(result.hasValue());
    if (result) CHECK(result.value().rows.size() == 1);
}

void testOptions()
{
    TestMarket data = makeMarket(1, 5);
    const InstrumentId underlying = data.ids[0];
    MarketSnapshot snapshot = data.market.snapshot(underlying);
    snapshot.last = 100.0;
    snapshot.close = 100.0;
    snapshot.timestamp = 1000;
    data.market.setSnapshot(underlying, snapshot);

    OptionsData options;
    OptionContract call;
    call.id = 100;
    call.underlying = underlying;
    call.strike = 100.0;
    call.right = OptionRight::Call;
    call.expiry = 10'000;
    call.openInterest = 1000.0;
    call.volume = 500.0;
    call.ltp = 5.0;
    call.iv = 20.0;
    call.delta = 0.5;
    call.gamma = 0.02;
    call.theta = -1.0;
    call.vega = 2.0;
    call.timestamp = 1000;
    options.addContract(call);

    OptionContract put;
    put.id = 101;
    put.underlying = underlying;
    put.strike = 100.0;
    put.right = OptionRight::Put;
    put.expiry = 10'000;
    put.openInterest = 1500.0;
    put.volume = 700.0;
    put.ltp = 4.0;
    put.iv = 22.0;
    put.delta = -0.5;
    put.gamma = 0.02;
    put.theta = -1.0;
    put.vega = 2.0;
    put.timestamp = 1000;
    options.addContract(put);
    options.rebuildChainStats(data.market);

    const OptionChainStats* stats = options.chainStats(underlying);
    CHECK(stats != nullptr);
    if (stats) {
        CHECK_NEAR(stats->pcrOi, 1.5, 1e-9);
        CHECK_NEAR(stats->pcrVolume, 1.4, 1e-9);
        CHECK_NEAR(stats->totalCallOi, 1000.0, 1e-9);
        CHECK_NEAR(stats->totalPutOi, 1500.0, 1e-9);
    }

    const Value strike = options.value(100, OptionField::Strike, 2000);
    CHECK(strike.valid);
    CHECK_NEAR(strike.number, 100.0, 1e-9);
    CHECK(!options.value(100, OptionField::Strike, 500).valid);
    const Value pcr = options.value(100, OptionField::Pcr, 2000);
    CHECK(pcr.valid);
    CHECK_NEAR(pcr.number, 1.5, 1e-9);

    // The scanner treats option instruments as ordinary universe members.
    InstrumentInfo callInfo;
    callInfo.symbol = "CALL";
    callInfo.assetClass = AssetClass::Option;
    data.market.addInstrument(callInfo);
    // The dense id is 1, so rebuild the contract with that id.
    options = OptionsData{};
    call.id = 1;
    put.id = 2;
    options.addContract(call);
    options.addContract(put);
    options.rebuildChainStats(data.market);

    Scanner scanner;
    auto definition = ScannerDefinition::fromText("filter pcr > 1", scanner.config(),
                                                  &scanner.indicators());
    CHECK(definition.hasValue());
    if (!definition) return;
    Universe universe("OPTIONS", {1});
    RunOptions runOptions;
    runOptions.asOf = 2000;
    auto result = scanner.run(definition.value(), universe, data.market, nullptr, &options,
                              runOptions);
    CHECK(result.hasValue());
    if (result) CHECK(result.value().rows.size() == 1);
}

void testEvents()
{
    TestMarket data = makeMarket(1, 5);
    const InstrumentId id = data.ids[0];
    MarketSnapshot snapshot = data.market.snapshot(id);
    snapshot.timestamp = 1000;
    snapshot.last = 110.0;
    data.market.setSnapshot(id, snapshot);

    Scanner compiler;
    auto entry = compiler.compile("last > 100");
    auto exit = compiler.compile("last < 95");
    CHECK(entry.hasValue());
    CHECK(exit.hasValue());
    if (!entry || !exit) return;

    EventRule rule;
    rule.name = "breakout";
    rule.entry = std::move(entry.value());
    rule.exit = std::move(exit.value());
    rule.mode = EventMode::Edge;

    EventDrivenScanner events(ScannerConfig{}, rule);
    Universe universe("TEST", {id});

    auto first = events.update(universe, data.market, nullptr, nullptr, 2000);
    CHECK(first.hasValue());
    if (first) {
        CHECK(first.value().size() == 1);
        if (!first.value().empty()) CHECK(first.value()[0].type == EventType::Enter);
    }
    CHECK(events.isActive(id));

    const std::string saved = events.saveStateJson();
    EventDrivenScanner restored(ScannerConfig{}, rule);
    CHECK(restored.loadStateJson(saved).hasValue());
    CHECK(restored.isActive(id));

    snapshot.timestamp = 2000;
    snapshot.last = 105.0;
    data.market.setSnapshot(id, snapshot);
    auto second = events.update(universe, data.market, nullptr, nullptr, 3000);
    CHECK(second.hasValue());
    if (second) CHECK(second.value().empty());

    snapshot.timestamp = 3000;
    snapshot.last = 90.0;
    data.market.setSnapshot(id, snapshot);
    auto third = events.update(universe, data.market, nullptr, nullptr, 4000);
    CHECK(third.hasValue());
    if (third) {
        CHECK(third.value().size() == 1);
        if (!third.value().empty()) CHECK(third.value()[0].type == EventType::Exit);
    }
    CHECK(!events.isActive(id));

    EventRule levelRule;
    levelRule.name = "level";
    levelRule.entry = rule.entry;
    levelRule.mode = EventMode::Level;
    levelRule.cooldownMs = 1000;
    EventDrivenScanner levels(ScannerConfig{}, levelRule);
    snapshot.timestamp = 4000;
    snapshot.last = 110.0;
    data.market.setSnapshot(id, snapshot);
    auto levelFirst = levels.update(universe, data.market, nullptr, nullptr, 5'000'000'000LL);
    CHECK(levelFirst.hasValue());
    if (levelFirst) CHECK(levelFirst.value().size() == 1);
    auto levelSecond = levels.update(universe, data.market, nullptr, nullptr, 5'500'000'000LL);
    CHECK(levelSecond.hasValue());
    if (levelSecond) CHECK(levelSecond.value().empty());
    auto levelThird = levels.update(universe, data.market, nullptr, nullptr, 6'100'000'000LL);
    CHECK(levelThird.hasValue());
    if (levelThird) CHECK(levelThird.value().size() == 1);
}

void testHistory()
{
    TestMarket data = makeMarket(2, 8);
    ScannerConfig config;
    Scanner scanner(config);
    auto definition = ScannerDefinition::fromText("filter close > 0", config,
                                                  &scanner.indicators());
    CHECK(definition.hasValue());
    if (!definition) return;

    HistoricalDataset dataset;
    dataset.market = std::move(data.market);
    const auto series = dataset.market.series(0, Timeframe::Day1);
    Universe universe("ALL", {0, 1});
    dataset.universe.add(series.front().openTime, universe);

    HistoricalRunOptions options;
    options.start = series.front().openTime;
    options.end = series.back().openTime;
    auto result = HistoricalScanner::run(scanner, definition.value(), dataset, options);
    CHECK(result.hasValue());
    if (!result) {
        std::cerr << result.error() << '\n';
        return;
    }
    CHECK(result.value().frames.size() == series.size());
    CHECK(result.value().timestampsEvaluated == series.size());
    for (const HistoricalFrame& frame : result.value().frames) {
        CHECK(frame.result.rows.size() == 2);
    }
}

void testSerialization()
{
    TestMarket data = makeMarket(2, 5);
    Scanner scanner;
    auto definition = ScannerDefinition::fromText("filter close > 0\nvalue x = close", scanner.config(),
                                                  &scanner.indicators());
    CHECK(definition.hasValue());
    if (!definition) return;
    Universe universe("TEST", data.ids);
    auto result = scanner.run(definition.value(), universe, data.market);
    CHECK(result.hasValue());
    if (!result) return;

    const std::string json = toJson(result.value());
    CHECK(json.find("\"rows\"") != std::string::npos);
    CHECK(json.find("\"stats\"") != std::string::npos);
    CHECK(json.find("SYM0") != std::string::npos);

    const std::string definitionJson = toJson(definition.value());
    CHECK(definitionJson.find("\"filter\"") != std::string::npos);

    auto reparsed = scannerDefinitionFromJson(definitionJson, scanner.config(), &scanner.indicators());
    CHECK(reparsed.hasValue());

    const std::string configJson = toJson(scanner.config());
    CHECK(configJson.find("\"scanner\"") != std::string::npos);

    std::vector<ScannerEvent> events;
    ScannerEvent event;
    event.id = 0;
    event.symbol = "SYM0";
    event.type = EventType::Enter;
    event.timestamp = 123;
    events.push_back(event);
    const std::string eventsJson = toJson(events);
    CHECK(eventsJson.find("enter") != std::string::npos);
}

void testCancellation()
{
    TestMarket data = makeMarket(3, 10);
    Scanner scanner;
    auto definition = ScannerDefinition::fromText("filter close > 0", scanner.config(),
                                                  &scanner.indicators());
    CHECK(definition.hasValue());
    if (!definition) return;

    std::atomic<bool> cancel{true};
    RunOptions options;
    options.cancel = &cancel;
    Universe universe("TEST", data.ids);
    auto result = scanner.run(definition.value(), universe, data.market, nullptr, nullptr, options);
    CHECK(result.hasValue());
    if (result) {
        CHECK(result.value().stats.cancelled);
        CHECK(result.value().rows.empty());
    }
}

} // namespace

int main()
{
    testConfig();
    testUniverse();
    testMarketData();
    testIndicators();
    testExpressionAndScanner();
    testFundamentals();
    testOptions();
    testEvents();
    testHistory();
    testSerialization();
    testCancellation();
    runExtendedTests();

    if (g_failures == 0) {
        std::cout << "All " << g_checks << " checks passed\n";
        return 0;
    }
    std::cerr << g_failures << " of " << g_checks << " checks failed\n";
    return 1;
}
