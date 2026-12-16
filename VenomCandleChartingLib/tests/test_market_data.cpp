#include <chrono>
#include <array>
#include <cmath>
#include <cstdio>
#include <unordered_map>
#include <filesystem>
#include <fstream>
#include <thread>
#include <vector>

#include "data/AggregationTimeframe.h"
#include "data/BrokerTickFeed.h"
#include "data/AsyncTickWriter.h"
#include "charts/Chart.h"
#include "charts/ChartManager.h"
#include "data/MarketDataEngine.h"
#include "data/MarketDataCache.h"
#include "data/MarketDataSource.h"
#include "data/DemoMarketDataSource.h"
#include "data/MultiTimeframeAggregator.h"
#include "data/PriceLevelAnalytics.h"
#include "data/TickPrefetcher.h"
#include "data/TickRingBuffer.h"
#include "data/TickStorage.h"

namespace {
int failures = 0;
void check(bool value, const char* expression, int line)
{
    if (!value) { ++failures; std::fprintf(stderr, "FAIL line %d: %s\n", line, expression); }
}
#define CHECK(x) check((x), #x, __LINE__)

class FakeMarketSource final : public vc::MarketDataSource {
public:
    void requestHistory(const vc::MarketHistoryRequest& request, HistoryCallback callback) override
    { requests[request.generation] = request; history[request.generation] = std::move(callback); }
    void subscribeLive(const std::string&, std::uint64_t generation, LiveCallback callback) override
    { live[generation] = std::move(callback); }
    void unsubscribe(std::uint64_t generation) noexcept override { unsubscribed.push_back(generation); }
    std::unordered_map<std::uint64_t, vc::MarketHistoryRequest> requests;
    std::unordered_map<std::uint64_t, HistoryCallback> history;
    std::unordered_map<std::uint64_t, LiveCallback> live;
    std::vector<std::uint64_t> unsubscribed;
};

vc::TimestampNs nseTime(int day, int hour, int minute, int second = 0)
{
    using namespace std::chrono;
    const sys_days date = 2025y / January / day;
    return duration_cast<nanoseconds>((date + hours{hour - 5} + minutes{minute - 30} + seconds{second}).time_since_epoch()).count();
}

std::filesystem::path freshPath()
{
    auto path = std::filesystem::temp_directory_path() / "venomcandle_ticks_test.bin";
    std::error_code ec;
    std::filesystem::remove(path, ec);
    return path;
}

void testRing()
{
    vc::TickRingBuffer<int> ring(3);
    CHECK(ring.tryPush(1)); CHECK(ring.tryPush(2)); CHECK(ring.tryPush(3));
    CHECK(!ring.tryPush(4)); CHECK(ring.dropped() == 1);
    int values[2]{};
    CHECK(ring.tryPop(values) == 2);
    CHECK(values[0] == 1 && values[1] == 2);
    CHECK(ring.tryPush(4));
    int tail[2]{};
    CHECK(ring.tryPop(tail) == 2);
    CHECK(tail[0] == 3 && tail[1] == 4);
}

void testStorageAndRecovery()
{
    const auto path = freshPath();
    {
        vc::TickFileStore store(path, 0.05, 2);
        store.append(vc::Tick{100, 100.10, 5, vc::TradeSide::Buy, 1});
        store.append(vc::Tick{101, 100.15, 7, vc::TradeSide::Sell, 3});
        store.append(vc::Tick{102, 100.20, 2, vc::TradeSide::Buy, 3});
        store.flush();
        CHECK(store.blockCount() == 2);
        const auto diagnostics = store.diagnostics();
        CHECK(diagnostics.missingSequences == 1);
        CHECK(diagnostics.duplicateSequences == 1);
        std::vector<vc::Tick> read;
        store.readRange(100, 102, read);
        CHECK(read.size() == 2);
        CHECK(read[0].side == vc::TradeSide::Buy && read[1].side == vc::TradeSide::Sell);
        CHECK(read[1].sequence == 3);
        CHECK(std::abs(read[0].price - 100.10) < 1e-9);
    }
    {
        std::ofstream tail(path, std::ios::binary | std::ios::app);
        tail.write("bad", 3);
    }
    {
        vc::TickFileStore recovered(path, 0.05, 4); // reopen with a different block size
        CHECK(recovered.blockCount() == 2);
        CHECK(recovered.diagnostics().recoveredTailBytes == 3);
        std::vector<vc::Tick> all;
        recovered.readRange(0, 1000, all);
        CHECK(all.size() == 3);
        recovered.append(vc::Tick{103, 100.25, 1, vc::TradeSide::Unknown, 4});
        recovered.flush();
        CHECK(recovered.diagnostics().missingSequences == 0);
        CHECK(recovered.diagnostics().duplicateSequences == 0);
        vc::PriceLevelIndex resumedIndex(0.05, 2);
        resumedIndex.setStorageBlockOffset(recovered.blockCount());
        const vc::Tick resumed[] = {{104, 100.30, 2, vc::TradeSide::Buy, 5},
                                    {105, 100.35, 3, vc::TradeSide::Sell, 6}};
        recovered.append(std::span<const vc::Tick>(resumed));
        resumedIndex.ingest(resumed[0]);
        resumedIndex.ingest(resumed[1]);
        recovered.flush();
        vc::PriceLevelAggregate resumedLevels(0.05);
        resumedIndex.query(104, 105, recovered, resumedLevels);
        CHECK(resumedLevels.levels().size() == 1);
        CHECK(resumedLevels.levels()[0].buyVolume == 2);
    }
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

void testSessionTimeframes()
{
    const auto open = nseTime(6, 9, 15);
    const auto oneMinute = vc::AggregationTimeframe::intraday(60);
    CHECK(oneMinute.bucketStart(open + 12'000'000'000LL) == open);
    CHECK(oneMinute.bucketStart(nseTime(6, 9, 16)) == open + 60'000'000'000LL);
    CHECK(!oneMinute.bucketStart(nseTime(6, 9, 14)).has_value());
    CHECK(!oneMinute.bucketStart(nseTime(5, 10, 0)).has_value()); // Sunday
    CHECK(vc::AggregationTimeframe::daily().bucketStart(nseTime(6, 12, 0)) == open);
    const auto weekly = vc::AggregationTimeframe::weekly();
    CHECK(weekly.bucketStart(nseTime(7, 12, 0)) == open);
    const auto monthly = vc::AggregationTimeframe::monthly();
    CHECK(monthly.bucketStart(nseTime(6, 12, 0)) == nseTime(1, 9, 15));
    CHECK(vc::AggregationTimeframe::intraday(180).id() != oneMinute.id());
}

void testAggregationAndAnalytics()
{
    const auto start = nseTime(6, 9, 15);
    const auto timeframe = vc::AggregationTimeframe::intraday(60);
    vc::MultiTimeframeAggregator bars;
    CHECK(bars.registerTimeframe(timeframe));
    CHECK(bars.registerTimeframe(vc::AggregationTimeframe::daily()));
    bars.ingest({start, 100.0, 3, vc::TradeSide::Buy});
    bars.ingest({start + 20'000'000'000LL, 101.0, 5, vc::TradeSide::Sell});
    auto candles = bars.candles(timeframe);
    CHECK(candles.size() == 1);
    CHECK(candles[0].open == 100.0 && candles[0].high == 101.0 && candles[0].close == 101.0);
    CHECK(candles[0].volume == 8.0);

    const auto path = freshPath();
    vc::TickFileStore store(path, 0.05, 2);
    vc::PriceLevelIndex index(0.05, 2);
    const vc::Tick trades[] = {{start, 100.10, 4, vc::TradeSide::Buy},
        {start + 1, 100.10, 6, vc::TradeSide::Sell}, {start + 2, 100.15, 3, vc::TradeSide::Unknown}};
    for (const auto& tick : trades) { store.append(tick); index.ingest(tick); }
    store.flush();
    vc::PriceLevelAggregate levels(0.05);
    index.query(start, start + 3, store, levels);
    const auto sorted = levels.levels();
    CHECK(sorted.size() == 2);
    CHECK(sorted[0].priceTicks == 2002);
    CHECK(sorted[0].buyVolume == 4 && sorted[0].sellVolume == 6);
    CHECK(sorted[1].unknownVolume == 3);
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

void testPrefetchAndAsyncWriter()
{
    const auto path = freshPath();
    {
        vc::TickFileStore store(path, 0.01, 4);
        vc::AsyncTickWriter writer(store, 64, 8);
        for (int i = 0; i < 16; ++i) CHECK(writer.submit(vc::Tick{i, 100.0 + i, 1, vc::TradeSide::Buy}));
        writer.flush();
        CHECK(store.blockCount() == 4);
        vc::TickPrefetcher cache(store, 1024 * 1024);
        cache.requestRange(0, 16, 0, 0);
        std::vector<vc::Tick> cached;
        bool ready = false;
        for (int wait = 0; wait < 500 && !ready; ++wait) {
            ready = cache.tryReadRange(0, 16, cached);
            if (!ready) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        CHECK(ready);
        CHECK(cached.size() == 16);
        CHECK(cache.stats().blockReads == 4);
    }
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

void testChartEngineIntegration()
{
    const auto path = freshPath();
    {
        vc::MarketDataEngine engine(path, 0.05, 128);
        vc::ChartConfig config;
        vc::Chart chart(config);
        chart.attachMarketDataEngine(&engine);
        const auto oneMinute = vc::AggregationTimeframe::intraday(60);
        CHECK(chart.setAggregationTimeframe(oneMinute));
        const auto start = nseTime(6, 9, 15);
        chart.submitTick({start, 150.0, 2, vc::TradeSide::Buy});
        CHECK(chart.processPendingData());
        CHECK(chart.series().size() == 1);
        chart.submitTick({start + 60'000'000'000LL, 151.0, 3, vc::TradeSide::Sell});
        CHECK(chart.processPendingData());
        CHECK(chart.series().size() == 2);
        CHECK(chart.series().back().openTime == start + 60'000'000'000LL);
    }
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

void testMarketSwitch()
{
    vc::ChartConfig config;
    config.timeframe = vc::Timeframe::minutes(1);
    FakeMarketSource source;
    vc::Chart chart(config);
    auto& pane = chart.createPane("kept pane");
    const auto* chartAddress = &chart;
    const vc::Candle first{60'000'000'000LL, 10, 12, 9, 11, 20};
    const vc::Candle second{120'000'000'000LL, 11, 13, 10, 12, 25};

    CHECK(chart.setMarket("AAA", source));
    const auto aaaGen = chart.marketGeneration();
    source.history[aaaGen](aaaGen, vc::MarketHistory{{first}, {{60'000'000'000LL, 10, 2, vc::TradeSide::Buy, 1}}});
    bool loadedA = false;
    for (int i = 0; i < 200 && !loadedA; ++i) {
        loadedA = chart.processPendingData();
        if (!loadedA) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(loadedA && chart.series().size() == 1 && chart.series()[0].close == 11);
    CHECK(chart.config().symbol == "AAA");
    const auto revisionA = chart.series().revision();

    CHECK(chart.setMarket("BBB", source));
    const auto bbbGen = chart.marketGeneration();
    CHECK(chart.series().size() == 1 && chart.series()[0].close == 11); // old market stays visible
    source.live[bbbGen](bbbGen, {180'000'000'000LL, 13, 1, vc::TradeSide::Buy, 8});
    source.history[bbbGen](bbbGen, vc::MarketHistory{{second}, {}});
    bool loadedB = false;
    for (int i = 0; i < 200 && !loadedB; ++i) {
        loadedB = chart.processPendingData();
        if (!loadedB) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(loadedB && chart.series().size() == 2 && chart.series()[0].close == 12);
    CHECK(chart.series().revision() > revisionA);
    CHECK(chart.series().back().close == 13); // buffered live tick follows the history snapshot
    CHECK(!source.unsubscribed.empty() && source.unsubscribed.front() == aaaGen);

    CHECK(chart.setMarket("AAA", source));
    bool restoredA = false;
    for (int i = 0; i < 200 && !restoredA; ++i) {
        restoredA = chart.processPendingData();
        if (!restoredA) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(restoredA && chart.config().symbol == "AAA" && chart.series()[0].close == 11);
    CHECK(&chart == chartAddress && chart.panes().size() == 1 && &chart.panes()[0] == &pane);
    const auto cachedA = chart.marketCache().candles("AAA", config.timeframe);
    const auto cachedATicks = chart.marketCache().ticks("AAA");
    CHECK(cachedA && cachedA->size() == 1);
    CHECK(cachedATicks && cachedATicks->size() == 1);

    CHECK(chart.setMarket("OLD", source));
    const auto oldGen = chart.marketGeneration();
    CHECK(chart.setMarket("NEW", source));
    const auto newGen = chart.marketGeneration();
    source.history[oldGen](oldGen, vc::MarketHistory{{first}, {}});
    source.history[newGen](newGen, vc::MarketHistory{{second}, {}});
    bool loadedNew = false;
    for (int i = 0; i < 200 && !loadedNew; ++i) {
        loadedNew = chart.processPendingData();
        if (!loadedNew) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(loadedNew && chart.config().symbol == "NEW" && chart.series()[0].close == 12);
}

void testDemo2ProvidesHistory()
{
    vc::ChartConfig config;
    config.timeframe = vc::Timeframe::minutes(1);
    vc::DemoMarketDataSource source;
    vc::Chart chart(config);
    const vc::Instrument demo2{"SIM:DEMO2", "Demo Test Instrument", "DEMO2", "SIM"};
    CHECK(chart.setMarket(demo2, source));

    bool loaded = false;
    for (int i = 0; i < 3000 && !loaded; ++i) {
        loaded = chart.processPendingData() && !chart.series().empty();
        if (!loaded) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(loaded);
    CHECK(chart.config().symbol == "DEMO2");
    CHECK(chart.series().size() > 1000);
    CHECK(chart.series().back().close > 300.0 && chart.series().back().close < 700.0);
}

void testTimeAndSalesRing()
{
    vc::TimeAndSalesBuffer tape(3);
    for (int i = 1; i <= 5; ++i)
        tape.push(vc::Tick{i, 100.0 + i, static_cast<double>(i), vc::TradeSide::Buy});
    CHECK(tape.size() == 3);
    const auto lastTwo = tape.snapshot(2);
    CHECK(lastTwo.size() == 2);
    CHECK(lastTwo[0].timestamp == 4 && lastTwo[1].timestamp == 5);
}

void testSharedChartSymbolSwitchIsIndependent()
{
    vc::DemoMarketDataSource source;
    vc::ChartManager charts;
    vc::ChartConfig config;
    config.timeframe = vc::Timeframe::minutes(1);
    auto& first = charts.createChart("first", config);
    const std::array<vc::Candle, 1> initial{{{60'000'000'000LL, 249, 251, 248, 250, 20}}};
    first.loadHistoricalCandles(initial);
    auto& second = charts.createChart("second", config);
    CHECK(second.sharedDataFollower());
    CHECK(&first.series() == &second.series());
    first.submitTick({2, 250.5, 12.0, vc::TradeSide::Buy});
    CHECK(second.recentTrades(10).size() == 1);
    second.setPlotRect({0.0, 0.0, 800.0, 400.0});
    second.viewport().panPrice(20.0);
    CHECK(!second.viewport().autoScale());

    const vc::Instrument demo2{"SIM:DEMO2", "Demo Test Instrument", "DEMO2", "SIM"};
    CHECK(second.setMarket(demo2, source));
    CHECK(second.viewport().autoScale());
    CHECK(!second.sharedDataFollower());
    CHECK(second.recentTrades(10).empty());
    CHECK(first.recentTrades(10).size() == 1);
    CHECK(first.config().symbol == "DEMO");
    CHECK(second.config().symbol == "DEMO2");
    CHECK(&first.series() != &second.series());

    bool loaded = false;
    for (int i = 0; i < 3000 && !loaded; ++i) {
        charts.processPendingData();
        loaded = !second.series().empty();
        if (!loaded) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(loaded);
    CHECK(second.series().size() > 1000);
    CHECK(first.series().size() == 1 && first.series().back().close == 250);
    second.updateScale();
    CHECK(second.viewport().priceMin() < second.series().back().close);
    CHECK(second.viewport().priceMax() > second.series().back().close);
}

void testMarketCacheLimits()
{
    vc::MarketDataCache cache({sizeof(vc::Candle), sizeof(vc::Tick)});
    const vc::Candle a{1, 1, 1, 1, 1, 1};
    const vc::Candle b{2, 2, 2, 2, 2, 1};
    cache.putCandles("AAA", vc::Timeframe::minutes(1), {a});
    CHECK(cache.candles("AAA", vc::Timeframe::minutes(1)) != nullptr);
    cache.putCandles("BBB", vc::Timeframe::minutes(1), {b});
    CHECK(cache.candles("AAA", vc::Timeframe::minutes(1)) == nullptr);
    CHECK(cache.candles("BBB", vc::Timeframe::minutes(1)) != nullptr);
    cache.putTicks("AAA", {{1, 1, 1, vc::TradeSide::Buy}});
    CHECK(cache.ticks("AAA") != nullptr);
    cache.putTicks("BBB", {{2, 2, 1, vc::TradeSide::Sell}});
    CHECK(cache.ticks("AAA") == nullptr);
    CHECK(cache.ticks("BBB") != nullptr);
}

void testBrokerTickFeed()
{
    const auto path = freshPath();
    {
        vc::MarketDataEngine engine(path, 0.05, 32);
        vc::BrokerTickFeed feed(engine);
        const auto start = nseTime(6, 9, 15);
        const vc::Tick history[] = {{start, 100.0, 2, vc::TradeSide::Buy, 10},
                                    {start + 1, 100.05, 3, vc::TradeSide::Sell, 11}};
        CHECK(feed.onHistoricalTicks(history) == 2);
        CHECK(feed.onLiveTick({start + 2, 100.10, 1, vc::TradeSide::Buy, 12}));
        engine.flush();
        const auto stats = feed.stats();
        CHECK(stats.historicalAccepted == 2);
        CHECK(stats.liveAccepted == 1);
        CHECK(stats.rejected == 0);
        std::vector<vc::Tick> stored;
        engine.tickStore().readRange(start, start + 3, stored);
        CHECK(stored.size() == 3);
        CHECK(engine.candles(vc::AggregationTimeframe::intraday(60)).size() == 1);
    }
    std::error_code ec;
    std::filesystem::remove(path, ec);
}
}

int main()
{
    testRing();
    testStorageAndRecovery();
    testSessionTimeframes();
    testAggregationAndAnalytics();
    testPrefetchAndAsyncWriter();
    testChartEngineIntegration();
    testMarketSwitch();
    testDemo2ProvidesHistory();
    testTimeAndSalesRing();
    testSharedChartSymbolSwitchIsIndependent();
    testMarketCacheLimits();
    testBrokerTickFeed();
    if (failures == 0) { std::puts("All market-data checks passed."); return 0; }
    std::fprintf(stderr, "%d market-data checks failed.\n", failures);
    return 1;
}
