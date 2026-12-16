#include "venom/scanner/custom_scanners/returns_scanner.h"

#include <algorithm>
#include <chrono>

namespace vc::scanner::custom_scanners {
namespace {

TimestampNs subtractCalendarMonths(TimestampNs timestamp, int months)
{
    using namespace std::chrono;
    constexpr TimestampNs nsPerDay = 86'400'000'000'000LL;
    const TimestampNs days = timestamp / nsPerDay;
    const TimestampNs withinDay = timestamp % nsPerDay;
    const sys_days date{std::chrono::days{days}};
    year_month_day target{date};
    target -= std::chrono::months{months};
    if (!target.ok()) {
        const year_month_day_last last{target.year(), month_day_last{target.month()}};
        target = year_month_day{last};
    }
    return duration_cast<nanoseconds>(sys_days{target}.time_since_epoch()).count() + withinDay;
}

} // namespace

Result<ReturnScanResult> ReturnsScanner::scan(const Universe& universe,
                                              const MarketDataStore& market,
                                              const ReturnScanOptions& options)
{
    if (options.months != 1 && options.months != 2 && options.months != 3 &&
        options.months != 6 && options.months != 12) {
        return std::string("returns scanner months must be one of 1, 2, 3, 6, or 12");
    }

    ReturnScanResult result;
    result.universe = universe.name();
    result.months = options.months;
    result.direction = options.direction;
    std::vector<InstrumentId> ids;
    std::vector<Value> returns;
    ids.reserve(universe.size());
    returns.reserve(universe.size());
    for (const InstrumentId id : universe.ids()) {
        if (id >= market.size()) continue;
        const auto candles = market.series(id, options.timeframe);
        const Candle* latest = nullptr;
        for (auto it = candles.rbegin(); it != candles.rend(); ++it) {
            if (it->isValid()) { latest = &*it; break; }
        }
        Value value = Value::missing();
        if (latest && latest->close > 0.0) {
            const TimestampNs cutoff = subtractCalendarMonths(latest->openTime, options.months);
            const Candle* baseline = nullptr;
            for (const auto& candle : candles) {
                if (candle.openTime > cutoff) break;
                if (candle.isValid() && candle.close > 0.0) baseline = &candle;
            }
            if (baseline) value = Value::of((latest->close / baseline->close - 1.0) * 100.0);
        }
        ids.push_back(id);
        returns.push_back(value);
    }

    RankOptions rankOptions;
    rankOptions.ascending = options.direction == ReturnDirection::Losers;
    rankOptions.limit = options.limit;
    rankOptions.computePercentile = false;
    rankOptions.computeZScore = false;
    auto ranked = rankValues(ids, returns, rankOptions);
    if (!ranked) return ranked.error();
    for (const auto& item : ranked.value()) {
        if (item.valid && item.rank != 0) result.rows.push_back({item.id, item.value, item.rank});
    }
    std::sort(result.rows.begin(), result.rows.end(), [](const auto& a, const auto& b) {
        return a.rank != b.rank ? a.rank < b.rank : a.id < b.id;
    });
    return result;
}

} // namespace vc::scanner::custom_scanners
