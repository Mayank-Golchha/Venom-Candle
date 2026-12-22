#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "charts/Chart.h"
#include "charts/ChartViewport.h"
#include "data/CandleBuilder.h"
#include "data/CandleSeries.h"
#include "data/Timeframe.h"
#include "data/TpoProfile.h"
#include "data/TpoMinuteStore.h"
#include "utils/Math.h"

namespace {

using vc::TimestampNs;

int g_failures = 0;
int g_checks = 0;

void checkImpl(bool condition, const char* expression, const char* file, int line)
{
    ++g_checks;
    if (!condition) {
        ++g_failures;
        std::fprintf(stderr, "FAIL %s:%d  %s\n", file, line, expression);
    }
}

#define CHECK(expression) checkImpl((expression), #expression, __FILE__, __LINE__)

bool nearlyEqual(double a, double b, double tolerance = 1e-9)
{
    return std::abs(a - b) <= tolerance * std::max({1.0, std::abs(a), std::abs(b)});
}

constexpr TimestampNs kSecond = 1'000'000'000LL;

void testTimeframe()
{
    const auto parsed = vc::Timeframe::parse("5m");
    CHECK(parsed.has_value());
    CHECK(parsed->secondsCount() == 300);
    CHECK(parsed->toString() == "5m");

    CHECK(!vc::Timeframe::parse("5").has_value());
    CHECK(!vc::Timeframe::parse("m5").has_value());
    CHECK(!vc::Timeframe::parse("0m").has_value());

    const vc::Timeframe minute = vc::Timeframe::minutes(1);
    CHECK(minute.bucketStart(0) == 0);
    CHECK(minute.bucketStart(59 * kSecond) == 0);
    CHECK(minute.bucketStart(60 * kSecond) == 60 * kSecond);
    CHECK(minute.bucketStart(125 * kSecond) == 120 * kSecond);
    CHECK(minute.bucketStart(-1) == -60 * kSecond);

    const vc::Timeframe hour = vc::Timeframe::hours(1);
    CHECK(hour.toString() == "1h");
    CHECK(hour.bucketStart(3'599 * kSecond) == 0);
    CHECK(hour.bucketStart(3'600 * kSecond) == 3'600 * kSecond);
}

void testCandleBuilder()
{
    vc::CandleSeries series(vc::Timeframe::minutes(1), 0);
    vc::CandleBuilder builder(vc::Timeframe::minutes(1));

    auto push = [&](TimestampNs time, double price, double quantity) {
        return builder.push(vc::Tick{time, price, quantity}, series);
    };

    CHECK(push(0, 100.0, 1.0).result == vc::CandleBuilder::Result::Appended);
    CHECK(series.size() == 1);
    CHECK(series.back().openTime == 0);
    CHECK(nearlyEqual(series.back().open, 100.0));
    CHECK(nearlyEqual(series.back().high, 100.0));
    CHECK(nearlyEqual(series.back().low, 100.0));
    CHECK(nearlyEqual(series.back().close, 100.0));
    CHECK(nearlyEqual(series.back().volume, 1.0));

    CHECK(push(30 * kSecond, 105.0, 2.0).result == vc::CandleBuilder::Result::Updated);
    CHECK(series.size() == 1);
    CHECK(nearlyEqual(series.back().high, 105.0));
    CHECK(nearlyEqual(series.back().low, 100.0));
    CHECK(nearlyEqual(series.back().close, 105.0));
    CHECK(nearlyEqual(series.back().volume, 3.0));

    CHECK(push(45 * kSecond, 95.0, 1.0).result == vc::CandleBuilder::Result::Updated);
    CHECK(nearlyEqual(series.back().low, 95.0));
    CHECK(nearlyEqual(series.back().high, 105.0));
    CHECK(nearlyEqual(series.back().close, 95.0));

    // Exact boundary opens a new candle.
    CHECK(push(60 * kSecond, 99.0, 4.0).result == vc::CandleBuilder::Result::Appended);
    CHECK(series.size() == 2);
    CHECK(series.back().openTime == 60 * kSecond);
    CHECK(nearlyEqual(series.back().open, 99.0));
    CHECK(nearlyEqual(series.back().volume, 4.0));

    // Late tick for the already closed candle must not rewrite history.
    CHECK(push(30 * kSecond, 500.0, 10.0).result == vc::CandleBuilder::Result::Ignored);
    CHECK(series.size() == 2);
    CHECK(nearlyEqual(series[0].close, 95.0));
    CHECK(nearlyEqual(series[1].close, 99.0));

    // Invalid ticks are ignored.
    CHECK(builder.push(vc::Tick{70 * kSecond, -1.0, 1.0}, series).result == vc::CandleBuilder::Result::Ignored);
    CHECK(builder.push(vc::Tick{70 * kSecond, std::nan(""), 1.0}, series).result == vc::CandleBuilder::Result::Ignored);
    CHECK(series.size() == 2);

    // Priming from an existing series resumes the current bucket.
    vc::CandleSeries primed(vc::Timeframe::minutes(1), 0);
    vc::CandleBuilder resumed(vc::Timeframe::minutes(1));
    primed.append(vc::Candle{120 * kSecond, 10.0, 11.0, 9.0, 10.5, 5.0});
    resumed.primeFrom(primed);
    CHECK(resumed.hasCurrent());
    CHECK(resumed.currentBucketStart() == 120 * kSecond);
    CHECK(resumed.push(vc::Tick{130 * kSecond, 12.0, 1.0}, primed).result == vc::CandleBuilder::Result::Updated);
    CHECK(primed.size() == 1);
    CHECK(nearlyEqual(primed.back().high, 12.0));
}

void testSeriesLod()
{
    vc::CandleSeries series(vc::Timeframe::minutes(1), 0);
    for (int i = 0; i < 1000; ++i) {
        vc::Candle candle;
        candle.openTime = static_cast<TimestampNs>(i) * 60 * kSecond;
        candle.open = static_cast<double>(i);
        candle.high = static_cast<double>(i) + 2.0;
        candle.low = static_cast<double>(i) - 1.0;
        candle.close = static_cast<double>(i) + 1.0;
        candle.volume = 1.0;
        series.append(candle);
    }

    const std::vector<vc::Candle>& level1 = series.lodCandles(1);
    CHECK(level1.size() == 500);
    CHECK(nearlyEqual(level1[0].open, 0.0));
    CHECK(nearlyEqual(level1[0].high, 3.0));
    CHECK(nearlyEqual(level1[0].low, -1.0));
    CHECK(nearlyEqual(level1[0].close, 2.0));
    CHECK(nearlyEqual(level1[0].volume, 2.0));
    CHECK(level1[0].openTime == 0);

    const std::vector<vc::Candle>& level2 = series.lodCandles(2);
    CHECK(level2.size() == 250);
    CHECK(nearlyEqual(level2[0].open, 0.0));
    CHECK(nearlyEqual(level2[0].high, 5.0));
    CHECK(nearlyEqual(level2[0].low, -1.0));
    CHECK(nearlyEqual(level2[0].close, 4.0));
    CHECK(nearlyEqual(level2[0].volume, 4.0));

    // Appending a candle that starts a new group extends the tail.
    series.append(vc::Candle{1000 * 60 * kSecond, 1000.0, 1002.0, 999.0, 1001.0, 1.0});
    CHECK(series.lodCandles(1).size() == 501);
    CHECK(nearlyEqual(series.lodCandles(1).back().close, 1001.0));

    // A second candle joins the open group and updates the tail aggregate.
    series.append(vc::Candle{1001 * 60 * kSecond, 1001.0, 1005.0, 998.0, 1004.0, 1.0});
    CHECK(series.lodCandles(1).size() == 501);
    CHECK(nearlyEqual(series.lodCandles(1).back().high, 1005.0));
    CHECK(nearlyEqual(series.lodCandles(1).back().close, 1004.0));
    CHECK(nearlyEqual(series.lodCandles(1).back().volume, 2.0));

    // Updating the live candle must refresh the tail without a rebuild.
    vc::Candle live = series.back();
    live.close = 9000.0;
    live.high = 9000.0;
    series.updateLast(live);
    CHECK(nearlyEqual(series.lodCandles(1).back().close, 9000.0));

    CHECK(series.lodLevelForPixelsPerCandle(10.0, 2.0) == 0);
    CHECK(series.lodLevelForPixelsPerCandle(1.0, 2.0) == 1);
    CHECK(series.lodLevelForPixelsPerCandle(0.5, 2.0) == 2);
    CHECK(series.lodLevelForPixelsPerCandle(0.25, 2.0) == 3);

    // Retention trims in chunks and keeps the newest candles.
    vc::CandleSeries retained(vc::Timeframe::minutes(1), 100);
    for (int i = 0; i < 250; ++i) {
        retained.append(vc::Candle{static_cast<TimestampNs>(i) * 60 * kSecond,
                                   static_cast<double>(i), static_cast<double>(i),
                                   static_cast<double>(i), static_cast<double>(i), 1.0});
    }
    CHECK(retained.size() <= 100);
    CHECK(retained.size() == 100);
    CHECK(retained.back().openTime == 249 * 60 * kSecond);
    CHECK(retained[0].openTime == 150 * 60 * kSecond);
}

void testChartPipeline()
{
    vc::ChartConfig config;
    config.symbol = "TEST";
    config.timeframe = vc::Timeframe::minutes(1);
    config.maxCandles = 1000;

    vc::Chart chart(config);
    CHECK(chart.series().empty());
    CHECK(!chart.processPendingData());

    chart.submitTick(vc::Tick{0, 10.0, 1.0});
    chart.submitTick(vc::Tick{10 * kSecond, 12.0, 2.0});
    chart.submitTick(vc::Tick{70 * kSecond, 11.0, 1.0});
    CHECK(chart.pendingTicks() == 3);
    CHECK(chart.processPendingData());
    CHECK(chart.pendingTicks() == 0);
    CHECK(chart.series().size() == 2);
    CHECK(nearlyEqual(chart.series()[0].high, 12.0));
    CHECK(nearlyEqual(chart.series()[1].open, 11.0));

    std::vector<vc::Tick> batch;
    batch.push_back(vc::Tick{130 * kSecond, 20.0, 1.0});
    batch.push_back(vc::Tick{140 * kSecond, 18.0, 1.0});
    batch.push_back(vc::Tick{150 * kSecond, 21.0, 1.0});
    chart.submitTicks(batch);
    CHECK(chart.processPendingData());
    CHECK(chart.series().size() == 3);
    CHECK(nearlyEqual(chart.series().back().open, 20.0));
    CHECK(nearlyEqual(chart.series().back().high, 21.0));
    CHECK(nearlyEqual(chart.series().back().low, 18.0));
    CHECK(nearlyEqual(chart.series().back().close, 21.0));
    CHECK(nearlyEqual(chart.series().back().volume, 3.0));

    // Historical data replaces the series and resets the builder.
    std::vector<vc::Candle> history(10);
    for (std::size_t i = 0; i < history.size(); ++i) {
        history[i].openTime = static_cast<vc::TimestampNs>(i) * 60 * kSecond;
        history[i].open = 100.0 + static_cast<double>(i);
        history[i].high = history[i].open + 1.0;
        history[i].low = history[i].open - 1.0;
        history[i].close = history[i].open + 0.5;
        history[i].volume = 10.0;
    }
    chart.loadHistoricalCandles(history);
    CHECK(chart.series().size() == 10);
    CHECK(nearlyEqual(chart.series().back().close, 109.5));

    // A tick inside the last historical bucket updates it rather than appending.
    chart.submitTick(vc::Tick{9 * 60 * kSecond + kSecond, 111.0, 1.0});
    CHECK(chart.processPendingData());
    CHECK(chart.series().size() == 10);
    CHECK(nearlyEqual(chart.series().back().high, 111.0));
    CHECK(nearlyEqual(chart.series().back().close, 111.0));

    // The next bucket appends.
    chart.submitTick(vc::Tick{10 * 60 * kSecond, 120.0, 1.0});
    CHECK(chart.processPendingData());
    CHECK(chart.series().size() == 11);
    CHECK(chart.series().back().openTime == 10 * 60 * kSecond);
}

void testViewport()
{
    vc::ChartViewConfig config;
    config.initialVisibleCandles = 100.0;
    config.rightMarginPixels = 0.0;

    vc::ChartViewport viewport(config);
    viewport.resetView(1000);
    viewport.setPlotRect(vc::Rect{0.0, 0.0, 1000.0, 500.0});
    CHECK(viewport.plotRect().w == 1000.0);
    CHECK(nearlyEqual(viewport.pixelsPerCandle(), 10.0));
    CHECK(viewport.followLatest());

    const double index = 850.25;
    CHECK(nearlyEqual(viewport.indexAtX(viewport.xForIndex(index)), index, 1e-6));

    const double price = 123.456;
    CHECK(nearlyEqual(viewport.priceAtY(viewport.yForPrice(price)), price, 1e-6));

    viewport.setAutoScaleRange(100.0, 200.0);
    CHECK(viewport.priceMin() < 100.0);
    CHECK(viewport.priceMax() > 200.0);

    const double beforeZoom = viewport.pixelsPerCandle();
    const double anchorX = 400.0;
    const double anchorIndex = viewport.indexAtX(anchorX);
    viewport.zoomTimeAt(anchorX, 2.0);
    CHECK(nearlyEqual(viewport.pixelsPerCandle(), beforeZoom * 2.0));
    CHECK(nearlyEqual(viewport.indexAtX(anchorX), anchorIndex, 1e-6));
    CHECK(!viewport.followLatest());

    viewport.panTime(-100.0);
    CHECK(viewport.leftIndex() > 0.0);

    const auto [first, last] = viewport.visibleBaseRange(1000);
    CHECK(first < last);
    CHECK(last < 1000);

    viewport.resetView(1000);
    CHECK(viewport.followLatest());
    CHECK(viewport.autoScale());

    viewport.zoomPriceAt(250.0, 0.5);
    CHECK(!viewport.autoScale());
}

void testNiceSteps()
{
    CHECK(nearlyEqual(vc::nicePriceStep(0.9), 1.0));
    CHECK(nearlyEqual(vc::nicePriceStep(1.1), 2.0));
    CHECK(nearlyEqual(vc::nicePriceStep(2.1), 2.5));
    CHECK(nearlyEqual(vc::nicePriceStep(3.0), 5.0));
    CHECK(nearlyEqual(vc::nicePriceStep(6.0), 10.0));
    CHECK(nearlyEqual(vc::nicePriceStep(0.03), 0.05));

    CHECK(vc::niceIndexStep(0.9) == 1);
    CHECK(vc::niceIndexStep(1.1) == 2);
    CHECK(vc::niceIndexStep(3.0) == 5);
    CHECK(vc::niceIndexStep(6.0) == 10);
    CHECK(vc::niceIndexStep(12.0) == 20);
}

void testTpoProfile()
{
    constexpr TimestampNs minute = 60'000'000'000LL;
    const vc::Candle parent{0, 100, 102, 100, 101, 0};
    const std::vector<vc::Candle> minutes{
        {0, 100, 101, 100, 101, 0},
        {minute, 101, 102, 101, 102, 0},
        {2 * minute, 101, 101, 101, 101, 0}};
    const auto profile = vc::makeTpoProfile(parent, minutes, 1);
    CHECK(profile.rows.size() == 3);
    CHECK(profile.rows[0] == "A");
    CHECK(profile.rows[1] == "ABC");
    CHECK(profile.rows[2] == "B");
    CHECK(profile.poc == 1);
    CHECK(profile.valueLow == 0 || profile.valueLow == 1);
    CHECK(profile.valueHigh == 1 || profile.valueHigh == 2);
    vc::TpoMinuteStore store;
    store.mergeHistory(minutes);
    const auto initial = store.changesSince(0);
    CHECK(initial.all);
    store.addTick({3 * minute + 1, 103, 1});
    const auto changes = store.changesSince(initial.revision);
    CHECK(!changes.all && changes.minutes.size() == 1);
    CHECK(store.range(0, 4 * minute).size() == 4);
    CHECK(vc::tpoBracketSeconds(vc::Timeframe::minutes(15)) == 60);
    CHECK(vc::tpoBracketSeconds(vc::Timeframe::hours(1)) == 60);
    CHECK(vc::tpoBracketSeconds(vc::Timeframe::days(1)) == 1800);
    CHECK(vc::tpoBracketSeconds(vc::Timeframe::days(7)) == 86400);
    const auto halfHour = vc::makeTpoProfile(parent, minutes, 1, 1800);
    CHECK(halfHour.rows[0] == "A");
    CHECK(halfHour.rows[1] == "A");
    CHECK(halfHour.rows[2] == "A");
    std::vector<vc::Candle> days;
    for (int d = 0; d < 5; ++d) days.push_back({d * 86400LL * 1'000'000'000LL, 100, 102, 100, 101, 0});
    const auto week = vc::makeTpoProfile(parent, days, 1, 86400);
    CHECK(week.rows[1] == "ABCDE");
}

} // namespace

int main()
{
    testTimeframe();
    testCandleBuilder();
    testSeriesLod();
    testChartPipeline();
    testViewport();
    testNiceSteps();
    testTpoProfile();

    if (g_failures == 0) {
        std::printf("All %d checks passed.\n", g_checks);
        return 0;
    }

    std::fprintf(stderr, "%d of %d checks failed.\n", g_failures, g_checks);
    return 1;
}
