#include <cstdio>
#include <vector>

#include "data/ReplaySession.h"
#include "charts/Chart.h"
#include "charts/ChartManager.h"

namespace {
int failures = 0;
void check(bool value, const char* expression, int line)
{
    if (!value) { ++failures; std::fprintf(stderr, "FAIL line %d: %s\n", line, expression); }
}
#define CHECK(x) check((x), #x, __LINE__)

vc::Candle candle(vc::TimestampNs time, double price)
{
    return {time, price, price + 1.0, price - 1.0, price + 0.5, 10.0};
}
}

int main()
{
    constexpr vc::TimestampNs minute = 60'000'000'000LL;
    vc::MarketHistory history;
    history.candles = {candle(10 * minute, 30), candle(5 * minute, 20), candle(0, 10)};
    history.ticks = {{minute + 1, 10.5, 2.0}, {10 * minute + 1, 30.5, 4.0}};
    vc::ReplaySession replay;
    replay.load(std::move(history), vc::Timeframe::minutes(1));
    vc::ChartConfig liveConfig;
    liveConfig.symbol = "LIVE";
    liveConfig.timeframe = vc::Timeframe::minutes(1);
    vc::Chart liveChart(liveConfig);
    const std::vector<vc::Candle> liveCandles{candle(0, 100), candle(minute, 101)};
    liveChart.loadHistoricalCandles(liveCandles);
    vc::ChartManager charts;
    vc::Chart& managedLiveChart = charts.createChart("live", liveConfig);
    vc::Chart& managedReplayChart = charts.createIsolatedChart("replay", liveConfig);
    managedLiveChart.loadHistoricalCandles(liveCandles);
    CHECK(!managedReplayChart.sharedDataFollower());
    CHECK(&managedLiveChart.marketCache() != &managedReplayChart.marketCache());

    CHECK(replay.capabilities().candles);
    CHECK(replay.capabilities().ticks);
    CHECK(replay.capabilities().orderFlow);
    CHECK(!replay.capabilities().marketDepth);
    CHECK(!replay.capabilities().options);
    CHECK(!replay.capabilities().greeks);
    CHECK(replay.timestamp() == 10 * minute);

    CHECK(replay.startAt(5 * minute));
    CHECK(replay.timestamp() == 5 * minute);
    CHECK(replay.visibleCandles().size() == 2);
    CHECK(replay.visibleTicks().size() == 1);
    CHECK(liveChart.series().size() == 2);
    CHECK(liveChart.series()[1].close == 101.5);
    managedReplayChart.loadHistoricalCandles(replay.visibleCandles());
    CHECK(managedReplayChart.series().size() == 2);
    CHECK(managedLiveChart.series().size() == 2);

    replay.setTimeframe(vc::Timeframe::minutes(15));
    CHECK(replay.timestamp() == 5 * minute);
    const auto partialHigherTimeframe = replay.visibleCandles();
    CHECK(partialHigherTimeframe.size() == 1);
    CHECK(partialHigherTimeframe.front().high == 21.0);
    replay.setTimeframe(vc::Timeframe::minutes(5));
    CHECK(liveChart.series().size() == 2);
    CHECK(managedLiveChart.series()[1].close == 101.5);
    replay.setSpeed(0.5);
    replay.play();
    replay.advance(std::chrono::seconds(1));
    CHECK(replay.timestamp() == 5 * minute);
    replay.advance(std::chrono::seconds(1));
    CHECK(replay.timestamp() == 10 * minute);
    CHECK(replay.visibleCandles().size() == 3);
    CHECK(!replay.next());
    CHECK(!replay.playing());

    CHECK(replay.previous());
    CHECK(replay.timestamp() == 5 * minute);
    CHECK(replay.seek(0));
    CHECK(replay.timestamp() == 0);
    replay.setSpeed(2.0);
    CHECK(replay.speed() == 2.0);

    return failures == 0 ? 0 : 1;
}
