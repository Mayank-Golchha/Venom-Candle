#include "venom/scanner/market_data.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <numeric>
#include <unordered_set>

namespace vc::scanner {
namespace {

std::string upper(std::string_view text)
{
    std::string out(text);
    for (char& c : out) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return out;
}

std::string symbolKey(std::string_view exchange, std::string_view symbol)
{
    if (exchange.empty()) return upper(symbol);
    return upper(exchange) + ":" + upper(symbol);
}

bool snapshotUsable(const MarketSnapshot& snapshot, TimestampNs asOf)
{
    if (asOf == kNoTimestamp) return true;
    return snapshot.timestamp != kNoTimestamp && snapshot.timestamp <= asOf;
}

double percentChange(double current, double previous)
{
    if (!finite(current) || !finite(previous) || previous == 0.0) return kNaN;
    return (current / previous - 1.0) * 100.0;
}

double average(const std::vector<double>& values)
{
    double sum = 0.0;
    std::size_t count = 0;
    for (double value : values) {
        if (finite(value)) {
            sum += value;
            ++count;
        }
    }
    return count ? sum / static_cast<double>(count) : kNaN;
}

} // namespace

void MarketDataStore::reserve(std::size_t count)
{
    m_data.reserve(count);
    m_symbolIndex.reserve(count);
}

InstrumentId MarketDataStore::addInstrument(InstrumentInfo info)
{
    InstrumentId id = static_cast<InstrumentId>(m_data.size());
    info.id = id;
    InstrumentData data;
    data.info = std::move(info);
    if (!data.info.symbol.empty()) {
        m_symbolIndex[symbolKey(data.info.exchange, data.info.symbol)] = id;
        m_symbolIndex[symbolKey({}, data.info.symbol)] = id;
    }
    m_data.push_back(std::move(data));
    return id;
}

const MarketDataStore::InstrumentData& MarketDataStore::at(InstrumentId id) const
{
    return m_data.at(static_cast<std::size_t>(id));
}

const InstrumentInfo& MarketDataStore::instrument(InstrumentId id) const
{
    return at(id).info;
}

std::vector<const InstrumentInfo*> MarketDataStore::instruments() const
{
    std::vector<const InstrumentInfo*> out;
    out.reserve(m_data.size());
    for (const auto& data : m_data) out.push_back(&data.info);
    return out;
}

InstrumentId MarketDataStore::findSymbol(std::string_view symbol, std::string_view exchange) const
{
    if (symbol.empty()) return kInvalidInstrument;
    auto it = m_symbolIndex.find(symbolKey(exchange, symbol));
    if (it != m_symbolIndex.end()) return it->second;
    it = m_symbolIndex.find(symbolKey({}, symbol));
    return it == m_symbolIndex.end() ? kInvalidInstrument : it->second;
}

void MarketDataStore::touch(InstrumentData& data) noexcept
{
    data.revision = ++m_revision;
}

void MarketDataStore::setSnapshot(InstrumentId id, MarketSnapshot snapshot)
{
    auto& data = m_data.at(static_cast<std::size_t>(id));
    data.snapshot = std::move(snapshot);
    touch(data);
}

const MarketSnapshot& MarketDataStore::snapshot(InstrumentId id) const
{
    return at(id).snapshot;
}

void MarketDataStore::setSeries(InstrumentId id, Timeframe tf, std::vector<Candle> candles)
{
    auto& data = m_data.at(static_cast<std::size_t>(id));
    auto& series = data.series[timeframeIndex(tf)];
    series = std::move(candles);
    std::stable_sort(series.begin(), series.end(), [](const Candle& a, const Candle& b) {
        return a.openTime < b.openTime;
    });
    touch(data);
}

void MarketDataStore::appendBar(InstrumentId id, Timeframe tf, Candle candle)
{
    auto& data = m_data.at(static_cast<std::size_t>(id));
    auto& series = data.series[timeframeIndex(tf)];
    if (series.empty() || series.back().openTime <= candle.openTime) {
        series.push_back(std::move(candle));
    } else {
        auto it = std::upper_bound(series.begin(), series.end(), candle.openTime,
                                   [](TimestampNs time, const Candle& value) {
                                       return time < value.openTime;
                                   });
        series.insert(it, std::move(candle));
    }
    touch(data);
}

std::span<const Candle> MarketDataStore::series(InstrumentId id, Timeframe tf) const
{
    return at(id).series[timeframeIndex(tf)];
}

void MarketDataStore::setTrades(InstrumentId id, std::vector<Trade> trades)
{
    auto& data = m_data.at(static_cast<std::size_t>(id));
    data.trades = std::move(trades);
    std::stable_sort(data.trades.begin(), data.trades.end(), [](const Trade& a, const Trade& b) {
        return a.timestamp < b.timestamp;
    });
    touch(data);
}

void MarketDataStore::appendTrade(InstrumentId id, Trade trade)
{
    auto& data = m_data.at(static_cast<std::size_t>(id));
    if (data.trades.empty() || data.trades.back().timestamp <= trade.timestamp) {
        data.trades.push_back(std::move(trade));
    } else {
        auto it = std::upper_bound(data.trades.begin(), data.trades.end(), trade.timestamp,
                                   [](TimestampNs time, const Trade& value) {
                                       return time < value.timestamp;
                                   });
        data.trades.insert(it, std::move(trade));
    }
    touch(data);
}

std::span<const Trade> MarketDataStore::trades(InstrumentId id) const
{
    return at(id).trades;
}

void MarketDataStore::setOrderBook(InstrumentId id, OrderBook book)
{
    auto& data = m_data.at(static_cast<std::size_t>(id));
    data.book = std::move(book);
    data.hasBook = true;
    touch(data);
}

void MarketDataStore::setOrderBookHistory(InstrumentId id, std::vector<OrderBook> books)
{
    auto& data = m_data.at(static_cast<std::size_t>(id));
    data.bookHistory = std::move(books);
    std::stable_sort(data.bookHistory.begin(), data.bookHistory.end(),
                     [](const OrderBook& a, const OrderBook& b) { return a.timestamp < b.timestamp; });
    if (!data.bookHistory.empty()) {
        data.book = data.bookHistory.back();
        data.hasBook = true;
    }
    touch(data);
}

const OrderBook* MarketDataStore::orderBook(InstrumentId id) const noexcept
{
    const auto& data = m_data[static_cast<std::size_t>(id)];
    return data.hasBook ? &data.book : nullptr;
}

std::span<const OrderBook> MarketDataStore::orderBookHistory(InstrumentId id) const
{
    return at(id).bookHistory;
}

void MarketDataStore::setSession(SessionInfo session)
{
    m_session = std::move(session);
    ++m_revision;
}

std::uint64_t MarketDataStore::instrumentRevision(InstrumentId id) const
{
    return at(id).revision;
}

void MarketDataStore::clear()
{
    m_data.clear();
    m_symbolIndex.clear();
    m_session = {};
    ++m_revision;
}

// ---------------------------------------------------------------------------
// MarketDataView
// ---------------------------------------------------------------------------

MarketDataView::MarketDataView(const MarketDataStore& store,
                               TimestampNs asOf,
                               std::size_t warmupBars,
                               Timeframe primaryTimeframe)
    : m_store(&store), m_asOf(asOf), m_warmupBars(warmupBars), m_primary(primaryTimeframe)
{
}

void MarketDataView::ensureCounts() const
{
    std::lock_guard lock(m_countsMutex);
    if (m_countsReady) return;
    m_counts.resize(m_store->size());
    for (std::size_t i = 0; i < m_store->size(); ++i) {
        const InstrumentId id = static_cast<InstrumentId>(i);
        for (std::size_t t = 0; t < kTimeframeCount; ++t) {
            const auto series = m_store->series(id, static_cast<Timeframe>(t));
            std::size_t count = series.size();
            if (m_asOf != kNoTimestamp) {
                count = static_cast<std::size_t>(std::upper_bound(
                    series.begin(), series.end(), m_asOf,
                    [](TimestampNs time, const Candle& candle) { return time < candle.openTime; }) -
                    series.begin());
            }
            m_counts[i][t] = static_cast<std::uint32_t>(count);
        }
    }
    m_countsReady = true;
}

std::size_t MarketDataView::barCount(InstrumentId id, Timeframe tf) const
{
    ensureCounts();
    return m_counts[static_cast<std::size_t>(id)][timeframeIndex(tf)];
}

std::span<const Candle> MarketDataView::visibleSeries(InstrumentId id, Timeframe tf) const
{
    const auto full = m_store->series(id, tf);
    const std::size_t count = barCount(id, tf);
    return full.subspan(0, count);
}

const Candle* MarketDataView::bar(InstrumentId id, Timeframe tf, int offset) const
{
    if (offset < 0) return nullptr;
    const std::size_t count = barCount(id, tf);
    if (static_cast<std::size_t>(offset) >= count) return nullptr;
    return &m_store->series(id, tf)[count - 1 - static_cast<std::size_t>(offset)];
}

bool MarketDataView::meetsWarmup(InstrumentId id, Timeframe tf) const
{
    return m_warmupBars == 0 || barCount(id, tf) >= m_warmupBars;
}

std::size_t MarketDataView::localTimeMinutes(TimestampNs timestamp) const
{
    const std::int64_t seconds = timestamp / 1'000'000'000LL;
    std::int64_t minutes = (seconds + static_cast<std::int64_t>(m_store->session().timezoneOffsetMinutes) * 60) / 60;
    minutes %= 1440;
    if (minutes < 0) minutes += 1440;
    return static_cast<std::size_t>(minutes);
}

std::span<const Trade> MarketDataView::windowTrades(InstrumentId id, DurationNs window) const
{
    const auto trades = m_store->trades(id);
    if (trades.empty()) return {};
    TimestampNs end = m_asOf != kNoTimestamp ? m_asOf : trades.back().timestamp;
    TimestampNs start = end - window;
    auto first = std::lower_bound(trades.begin(), trades.end(), start,
                                  [](const Trade& trade, TimestampNs time) {
                                      return trade.timestamp < time;
                                  });
    auto last = std::upper_bound(first, trades.end(), end,
                                 [](TimestampNs time, const Trade& trade) {
                                     return time < trade.timestamp;
                                 });
    if (first == last) return {};
    return std::span<const Trade>(&*first, static_cast<std::size_t>(last - first));
}

Value MarketDataView::marketValue(InstrumentId id, MarketField field, int offset) const
{
    return marketValue(id, field, offset, m_primary);
}

Value MarketDataView::marketValue(InstrumentId id, MarketField field, int offset,
                                  Timeframe timeframe) const
{
    const auto& snap = m_store->snapshot(id);
    const bool snapOk = offset == 0 && snapshotUsable(snap, m_asOf);
    const Candle* candle = bar(id, timeframe, offset);
    const Candle* daily = bar(id, Timeframe::Day1, offset);
    const Candle* previousDaily = bar(id, Timeframe::Day1, offset + 1);
    const auto& info = m_store->instrument(id);

    auto fromCandle = [&](double Candle::*member) -> Value {
        if (candle && finite(candle->*member)) return Value::of(candle->*member);
        if (daily && finite(daily->*member)) return Value::of(daily->*member);
        if (snapOk) {
            if (member == &Candle::open && finite(snap.open)) return Value::of(snap.open);
            if (member == &Candle::high && finite(snap.high)) return Value::of(snap.high);
            if (member == &Candle::low && finite(snap.low)) return Value::of(snap.low);
            if (member == &Candle::close && finite(snap.close)) return Value::of(snap.close);
            if (member == &Candle::volume && finite(snap.volume)) return Value::of(snap.volume);
            if (member == &Candle::turnover && finite(snap.turnover)) return Value::of(snap.turnover);
        }
        return Value::missing();
    };

    auto last = [&]() -> Value {
        if (snapOk && finite(snap.last)) return Value::of(snap.last);
        if (candle && finite(candle->close)) return Value::of(candle->close);
        if (daily && finite(daily->close)) return Value::of(daily->close);
        if (snapOk && finite(snap.close)) return Value::of(snap.close);
        return Value::missing();
    };
    auto prevClose = [&]() -> Value {
        if (previousDaily && finite(previousDaily->close)) return Value::of(previousDaily->close);
        if (daily && offset > 0) return Value::missing();
        if (snapOk && finite(snap.prevClose)) return Value::of(snap.prevClose);
        if (offset > 0) {
            const Candle* previous = bar(id, timeframe, offset + 1);
            if (previous && finite(previous->close)) return Value::of(previous->close);
        }
        return Value::missing();
    };
    auto vwapAt = [&](int off) -> Value {
        if (off == 0 && snapOk && finite(snap.vwap)) return Value::of(snap.vwap);
        const Candle* c = bar(id, timeframe, off);
        if (c && finite(c->turnover) && finite(c->volume) && c->volume > 0.0) {
            return Value::of(c->turnover / c->volume);
        }
        return Value::missing();
    };

    switch (field) {
    case MarketField::Last: return last();
    case MarketField::Open: return fromCandle(&Candle::open);
    case MarketField::High: return fromCandle(&Candle::high);
    case MarketField::Low: return fromCandle(&Candle::low);
    case MarketField::Close: return fromCandle(&Candle::close);
    case MarketField::Volume: return fromCandle(&Candle::volume);
    case MarketField::Turnover: return fromCandle(&Candle::turnover);
    case MarketField::PrevClose: return prevClose();
    case MarketField::Change: {
        Value l = last();
        Value p = prevClose();
        if (!l.valid || !p.valid) return Value::missing();
        return Value::of(l.number - p.number);
    }
    case MarketField::ChangePct: {
        Value l = last();
        Value p = prevClose();
        if (!l.valid || !p.valid) return Value::missing();
        return Value::of(percentChange(l.number, p.number));
    }
    case MarketField::Vwap: return vwapAt(offset);
    case MarketField::AvgPrice:
        if (snapOk && finite(snap.avgPrice)) return Value::of(snap.avgPrice);
        if (candle && finite(candle->turnover) && finite(candle->volume) && candle->volume > 0.0) {
            return Value::of(candle->turnover / candle->volume);
        }
        return Value::missing();
    case MarketField::Bid:
        return snapOk && finite(snap.bid) ? Value::of(snap.bid) : Value::missing();
    case MarketField::Ask:
        return snapOk && finite(snap.ask) ? Value::of(snap.ask) : Value::missing();
    case MarketField::BidQty:
        return snapOk && finite(snap.bidQty) ? Value::of(snap.bidQty) : Value::missing();
    case MarketField::AskQty:
        return snapOk && finite(snap.askQty) ? Value::of(snap.askQty) : Value::missing();
    case MarketField::LastQty:
        return snapOk && finite(snap.lastQty) ? Value::of(snap.lastQty) : Value::missing();
    case MarketField::Spread:
        if (snapOk && finite(snap.bid) && finite(snap.ask) && snap.ask >= snap.bid) {
            return Value::of(snap.ask - snap.bid);
        }
        return Value::missing();
    case MarketField::SpreadPct: {
        if (snapOk && finite(snap.bid) && finite(snap.ask) && snap.ask >= snap.bid) {
            const double mid = (snap.bid + snap.ask) * 0.5;
            if (mid > 0.0) return Value::of((snap.ask - snap.bid) / mid * 100.0);
        }
        return Value::missing();
    }
    case MarketField::Microprice: {
        if (snapOk && finite(snap.bid) && finite(snap.ask) && finite(snap.bidQty) &&
            finite(snap.askQty) && (snap.bidQty + snap.askQty) > 0.0) {
            return Value::of((snap.bid * snap.askQty + snap.ask * snap.bidQty) /
                             (snap.bidQty + snap.askQty));
        }
        return Value::missing();
    }
    case MarketField::OpenInterest:
        if (snapOk && finite(snap.openInterest)) return Value::of(snap.openInterest);
        if (candle && finite(candle->openInterest)) return Value::of(candle->openInterest);
        return Value::missing();
    case MarketField::PrevOpenInterest:
        return snapOk && finite(snap.prevOpenInterest) ? Value::of(snap.prevOpenInterest) : Value::missing();
    case MarketField::OiChangePct: {
        Value oi = marketValue(id, MarketField::OpenInterest, offset);
        Value prev = marketValue(id, MarketField::PrevOpenInterest, offset);
        if (!oi.valid || !prev.valid) return Value::missing();
        return Value::of(percentChange(oi.number, prev.number));
    }
    case MarketField::DayHigh:
        if (snapOk && finite(snap.dayHigh)) return Value::of(snap.dayHigh);
        if (candle && finite(candle->high)) return Value::of(candle->high);
        return Value::missing();
    case MarketField::DayLow:
        if (snapOk && finite(snap.dayLow)) return Value::of(snap.dayLow);
        if (candle && finite(candle->low)) return Value::of(candle->low);
        return Value::missing();
    case MarketField::PrevDayHigh:
        if (previousDaily && finite(previousDaily->high)) return Value::of(previousDaily->high);
        return Value::missing();
    case MarketField::PrevDayLow:
        if (previousDaily && finite(previousDaily->low)) return Value::of(previousDaily->low);
        return Value::missing();
    case MarketField::GapPct: {
        Value open = marketValue(id, MarketField::Open, offset);
        Value prev = prevClose();
        if (!open.valid || !prev.valid) return Value::missing();
        return Value::of(percentChange(open.number, prev.number));
    }
    case MarketField::GapUp: {
        Value gap = marketValue(id, MarketField::GapPct, offset);
        return gap.valid ? Value::of(gap.number > 0.0 ? 1.0 : 0.0) : Value::missing();
    }
    case MarketField::GapDown: {
        Value gap = marketValue(id, MarketField::GapPct, offset);
        return gap.valid ? Value::of(gap.number < 0.0 ? 1.0 : 0.0) : Value::missing();
    }
    case MarketField::UpperCircuit:
        return snapOk && finite(snap.upperCircuit) ? Value::of(snap.upperCircuit) : Value::missing();
    case MarketField::LowerCircuit:
        return snapOk && finite(snap.lowerCircuit) ? Value::of(snap.lowerCircuit) : Value::missing();
    case MarketField::SettlementPrice:
        return snapOk && finite(snap.settlementPrice) ? Value::of(snap.settlementPrice) : Value::missing();
    case MarketField::Timestamp: {
        if (candle) return Value::of(static_cast<double>(candle->openTime));
        if (snapOk) return Value::of(static_cast<double>(snap.timestamp));
        return Value::missing();
    }
    case MarketField::RelativeVolume:
    case MarketField::VolumeSurge: {
        Value volume = marketValue(id, MarketField::Volume, offset);
        Value average = averageVolume(id, timeframe, 20, offset + 1);
        if (!volume.valid || !average.valid || average.number <= 0.0) return Value::missing();
        return Value::of(volume.number / average.number);
    }
    case MarketField::ConsecutiveBull:
    case MarketField::ConsecutiveBear: {
        const auto series = visibleSeries(id, timeframe);
        if (series.empty()) return Value::missing();
        int count = 0;
        for (std::size_t i = series.size(); i-- > 0;) {
            if (static_cast<int>(series.size() - 1 - i) < offset) continue;
            const Candle& c = series[i];
            if (!c.isValid()) break;
            if (field == MarketField::ConsecutiveBull && c.close >= c.open) ++count;
            else if (field == MarketField::ConsecutiveBear && c.close < c.open) ++count;
            else break;
        }
        return Value::of(static_cast<double>(count));
    }
    case MarketField::LargeCandle: {
        const Candle* c = candle;
        if (!c || !c->isValid()) return Value::missing();
        double sum = 0.0;
        int count = 0;
        for (int i = 1; i <= 20; ++i) {
            const Candle* p = bar(id, timeframe, offset + i);
            if (!p || !p->isValid()) break;
            sum += p->range();
            ++count;
        }
        if (count < 5) return Value::missing();
        const double averageRange = sum / count;
        return Value::of(c->range() > averageRange * 1.5 ? 1.0 : 0.0);
    }
    case MarketField::NewIntradayHigh:
    case MarketField::NewIntradayLow: {
        const Candle* c = candle;
        if (!c || !c->isValid()) return Value::missing();
        double extreme = field == MarketField::NewIntradayHigh ? c->high : c->low;
        const auto& session = m_store->session();
        const auto series = visibleSeries(id, timeframe);
        if (series.empty()) return Value::missing();
        bool compared = false;
        for (const auto& value : series) {
            if (session.sessionOpen != kNoTimestamp && value.openTime < session.sessionOpen) continue;
            if (!value.isValid()) continue;
            if (field == MarketField::NewIntradayHigh) {
                if (value.high > extreme) return Value::of(0.0);
            } else {
                if (value.low < extreme) return Value::of(0.0);
            }
            compared = true;
        }
        return compared ? Value::of(1.0) : Value::missing();
    }
    case MarketField::PriceVelocity: return priceVelocity(id, 1'000'000'000LL);
    case MarketField::TickMomentum: return tickMomentum(id, 5'000'000'000LL);
    case MarketField::ShortTermVolatility: return shortTermVolatility(id, 60'000'000'000LL);
    case MarketField::TradeImbalance: return tradeImbalance(id, 60'000'000'000LL);
    case MarketField::CumDelta: return cumulativeDelta(id, 60'000'000'000LL);
    case MarketField::LargeTradeRatio: return largeTradeRatio(id, 60'000'000'000LL);
    case MarketField::BidAskImbalance: {
        if (!snapOk || !finite(snap.bidQty) || !finite(snap.askQty)) return Value::missing();
        const double total = snap.bidQty + snap.askQty;
        return total > 0.0 ? Value::of((snap.bidQty - snap.askQty) / total * 100.0) : Value::missing();
    }
    case MarketField::DepthImbalance: return depthImbalance(id);
    case MarketField::SpreadWidening: return spreadWidening(id, 60'000'000'000LL);
    case MarketField::LiquidityDisappearance: return liquidityDisappearance(id, 60'000'000'000LL);
    case MarketField::TradeFrequency: return tradeFrequency(id, 60'000'000'000LL);
    case MarketField::AvgTradeSize: return avgTradeSize(id, 60'000'000'000LL);
    case MarketField::DayRangePct: {
        Value high = marketValue(id, MarketField::DayHigh, offset);
        Value low = marketValue(id, MarketField::DayLow, offset);
        Value close = marketValue(id, MarketField::Last, offset);
        if (!high.valid || !low.valid || !close.valid || close.number == 0.0) return Value::missing();
        return Value::of((high.number - low.number) / close.number * 100.0);
    }
    case MarketField::DistFromDayHighPct: {
        Value high = marketValue(id, MarketField::DayHigh, offset);
        Value lastValue = last();
        if (!high.valid || !lastValue.valid || high.number == 0.0) return Value::missing();
        return Value::of((lastValue.number - high.number) / high.number * 100.0);
    }
    case MarketField::DistFromDayLowPct: {
        Value low = marketValue(id, MarketField::DayLow, offset);
        Value lastValue = last();
        if (!low.valid || !lastValue.valid || low.number == 0.0) return Value::missing();
        return Value::of((lastValue.number - low.number) / low.number * 100.0);
    }
    case MarketField::DistFromVwapPct: {
        Value vwap = vwapAt(offset);
        Value lastValue = last();
        if (!vwap.valid || !lastValue.valid || vwap.number == 0.0) return Value::missing();
        return Value::of((lastValue.number - vwap.number) / vwap.number * 100.0);
    }
    case MarketField::DistFromVwapStd: {
        Value vwap = vwapAt(offset);
        Value lastValue = last();
        const auto series = visibleSeries(id, timeframe);
        if (!vwap.valid || !lastValue.valid || series.size() < 5) return Value::missing();
        const std::size_t count = std::min<std::size_t>(20, series.size());
        double sum = 0.0;
        double sumSq = 0.0;
        for (std::size_t i = series.size() - count; i < series.size(); ++i) {
            if (!finite(series[i].close)) return Value::missing();
            sum += series[i].close;
            sumSq += series[i].close * series[i].close;
        }
        const double mean = sum / count;
        const double variance = std::max(0.0, sumSq / count - mean * mean);
        const double stddev = std::sqrt(variance);
        if (stddev <= 0.0) return Value::missing();
        return Value::of((lastValue.number - vwap.number) / stddev);
    }
    case MarketField::VwapCrossAbove:
    case MarketField::VwapCrossBelow: {
        Value currentVwap = vwapAt(offset);
        Value currentLast = last();
        Value previousVwap = vwapAt(offset + 1);
        Value previousLast = marketValue(id, MarketField::Last, offset + 1);
        if (!currentVwap.valid || !currentLast.valid || !previousVwap.valid || !previousLast.valid) {
            return Value::missing();
        }
        const bool above = currentLast.number > currentVwap.number &&
                           previousLast.number <= previousVwap.number;
        const bool below = currentLast.number < currentVwap.number &&
                           previousLast.number >= previousVwap.number;
        return Value::of((field == MarketField::VwapCrossAbove ? above : below) ? 1.0 : 0.0);
    }
    case MarketField::HigherHigh:
    case MarketField::HigherLow:
    case MarketField::LowerHigh:
    case MarketField::LowerLow: {
        const Candle* current = candle;
        const Candle* previous = bar(id, timeframe, offset + 1);
        if (!current || !previous || !current->isValid() || !previous->isValid()) return Value::missing();
        bool result = false;
        if (field == MarketField::HigherHigh) result = current->high > previous->high;
        else if (field == MarketField::HigherLow) result = current->low > previous->low;
        else if (field == MarketField::LowerHigh) result = current->high < previous->high;
        else result = current->low < previous->low;
        return Value::of(result ? 1.0 : 0.0);
    }
    case MarketField::IsOption:
        return Value::of(info.assetClass == AssetClass::Option ? 1.0 : 0.0);
    case MarketField::IsFuture:
        return Value::of(info.assetClass == AssetClass::Future ? 1.0 : 0.0);
    }
    return Value::missing();
}

Value MarketDataView::priceVelocity(InstrumentId id, DurationNs window) const
{
    const auto trades = windowTrades(id, window);
    if (trades.size() < 2) return Value::missing();
    const auto& first = trades.front();
    const auto& last = trades.back();
    if (!finite(first.price) || !finite(last.price)) return Value::missing();
    const double seconds = static_cast<double>(last.timestamp - first.timestamp) / 1'000'000'000.0;
    if (seconds <= 0.0) return Value::missing();
    return Value::of((last.price - first.price) / seconds);
}

Value MarketDataView::tickMomentum(InstrumentId id, DurationNs window) const
{
    const auto trades = windowTrades(id, window);
    if (trades.size() < 2) return Value::missing();
    const auto& first = trades.front();
    const auto& last = trades.back();
    if (!finite(first.price) || !finite(last.price)) return Value::missing();
    return Value::of(percentChange(last.price, first.price));
}

Value MarketDataView::shortTermVolatility(InstrumentId id, DurationNs window) const
{
    const auto trades = windowTrades(id, window);
    if (trades.size() < 3) return Value::missing();
    std::vector<double> returns;
    returns.reserve(trades.size() - 1);
    for (std::size_t i = 1; i < trades.size(); ++i) {
        if (finite(trades[i].price) && finite(trades[i - 1].price) && trades[i - 1].price != 0.0) {
            returns.push_back(trades[i].price / trades[i - 1].price - 1.0);
        }
    }
    if (returns.size() < 2) return Value::missing();
    const double mean = average(returns);
    double sum = 0.0;
    for (double value : returns) sum += (value - mean) * (value - mean);
    return Value::of(std::sqrt(sum / static_cast<double>(returns.size() - 1)) * 100.0);
}

Value MarketDataView::tradeImbalance(InstrumentId id, DurationNs window) const
{
    const auto trades = windowTrades(id, window);
    if (trades.empty()) return Value::missing();
    double buy = 0.0;
    double sell = 0.0;
    for (const auto& trade : trades) {
        if (!finite(trade.quantity)) continue;
        if (trade.side == TradeSide::Buy) buy += trade.quantity;
        else if (trade.side == TradeSide::Sell) sell += trade.quantity;
    }
    const double total = buy + sell;
    if (total <= 0.0) return Value::missing();
    return Value::of((buy - sell) / total * 100.0);
}

Value MarketDataView::cumulativeDelta(InstrumentId id, DurationNs window) const
{
    const auto trades = windowTrades(id, window);
    if (trades.empty()) return Value::missing();
    double delta = 0.0;
    bool any = false;
    for (const auto& trade : trades) {
        if (!finite(trade.quantity)) continue;
        if (trade.side == TradeSide::Buy) {
            delta += trade.quantity;
            any = true;
        } else if (trade.side == TradeSide::Sell) {
            delta -= trade.quantity;
            any = true;
        }
    }
    return any ? Value::of(delta) : Value::missing();
}

Value MarketDataView::largeTradeRatio(InstrumentId id, DurationNs window, double multiplier) const
{
    const auto trades = windowTrades(id, window);
    if (trades.empty()) return Value::missing();
    double total = 0.0;
    std::size_t count = 0;
    for (const auto& trade : trades) {
        if (finite(trade.quantity)) {
            total += trade.quantity;
            ++count;
        }
    }
    if (count == 0 || total <= 0.0) return Value::missing();
    const double threshold = total / static_cast<double>(count) * multiplier;
    double large = 0.0;
    for (const auto& trade : trades) {
        if (finite(trade.quantity) && trade.quantity >= threshold) large += trade.quantity;
    }
    return Value::of(large / total * 100.0);
}

Value MarketDataView::depthImbalance(InstrumentId id) const
{
    const OrderBook* book = m_store->orderBook(id);
    if (!book || !book->valid()) return Value::missing();
    double bid = 0.0;
    double ask = 0.0;
    for (std::size_t i = 0; i < book->bidCount; ++i) {
        if (finite(book->bids[i].quantity)) bid += book->bids[i].quantity;
    }
    for (std::size_t i = 0; i < book->askCount; ++i) {
        if (finite(book->asks[i].quantity)) ask += book->asks[i].quantity;
    }
    const double total = bid + ask;
    return total > 0.0 ? Value::of((bid - ask) / total * 100.0) : Value::missing();
}

Value MarketDataView::spreadWidening(InstrumentId id, DurationNs window) const
{
    const auto books = m_store->orderBookHistory(id);
    if (books.size() < 2) return Value::missing();
    TimestampNs end = m_asOf != kNoTimestamp ? m_asOf : books.back().timestamp;
    TimestampNs start = end - window;
    const OrderBook* first = nullptr;
    const OrderBook* last = nullptr;
    for (const auto& book : books) {
        if (book.timestamp < start || book.timestamp > end) continue;
        if (!first) first = &book;
        last = &book;
    }
    if (!first || !last || first == last) return Value::missing();
    const double firstSpread = first->valid() ? first->asks[0].price - first->bids[0].price : kNaN;
    const double lastSpread = last->valid() ? last->asks[0].price - last->bids[0].price : kNaN;
    if (!finite(firstSpread) || !finite(lastSpread) || firstSpread == 0.0) return Value::missing();
    return Value::of((lastSpread - firstSpread) / firstSpread * 100.0);
}

Value MarketDataView::liquidityDisappearance(InstrumentId id, DurationNs window) const
{
    const auto books = m_store->orderBookHistory(id);
    if (books.size() < 2) return Value::missing();
    TimestampNs end = m_asOf != kNoTimestamp ? m_asOf : books.back().timestamp;
    TimestampNs start = end - window;
    const OrderBook* first = nullptr;
    const OrderBook* last = nullptr;
    for (const auto& book : books) {
        if (book.timestamp < start || book.timestamp > end) continue;
        if (!first) first = &book;
        last = &book;
    }
    if (!first || !last || first == last) return Value::missing();
    auto depth = [](const OrderBook& book) {
        double total = 0.0;
        for (std::size_t i = 0; i < book.bidCount; ++i) total += book.bids[i].quantity;
        for (std::size_t i = 0; i < book.askCount; ++i) total += book.asks[i].quantity;
        return total;
    };
    const double firstDepth = depth(*first);
    const double lastDepth = depth(*last);
    if (!finite(firstDepth) || firstDepth <= 0.0) return Value::missing();
    return Value::of((lastDepth - firstDepth) / firstDepth * 100.0);
}

Value MarketDataView::tradeFrequency(InstrumentId id, DurationNs window) const
{
    const auto trades = windowTrades(id, window);
    if (trades.empty()) return Value::missing();
    const double seconds = static_cast<double>(window) / 1'000'000'000.0;
    return seconds > 0.0 ? Value::of(static_cast<double>(trades.size()) / seconds) : Value::missing();
}

Value MarketDataView::avgTradeSize(InstrumentId id, DurationNs window) const
{
    const auto trades = windowTrades(id, window);
    if (trades.empty()) return Value::missing();
    double total = 0.0;
    std::size_t count = 0;
    for (const auto& trade : trades) {
        if (finite(trade.quantity)) {
            total += trade.quantity;
            ++count;
        }
    }
    return count ? Value::of(total / static_cast<double>(count)) : Value::missing();
}

Value MarketDataView::openingRangeHigh(InstrumentId id, int minutes) const
{
    const auto& session = m_store->session();
    if (session.sessionOpen == kNoTimestamp || minutes <= 0) return Value::missing();
    const TimestampNs end = session.sessionOpen + static_cast<TimestampNs>(minutes) * 60'000'000'000LL;
    Timeframe tf = Timeframe::Minute1;
    if (barCount(id, tf) == 0) tf = m_primary;
    const auto series = visibleSeries(id, tf);
    double high = kNaN;
    for (const auto& candle : series) {
        if (candle.openTime < session.sessionOpen || candle.openTime >= end) continue;
        if (!finite(candle.high)) continue;
        if (!finite(high) || candle.high > high) high = candle.high;
    }
    return finite(high) ? Value::of(high) : Value::missing();
}

Value MarketDataView::openingRangeLow(InstrumentId id, int minutes) const
{
    const auto& session = m_store->session();
    if (session.sessionOpen == kNoTimestamp || minutes <= 0) return Value::missing();
    const TimestampNs end = session.sessionOpen + static_cast<TimestampNs>(minutes) * 60'000'000'000LL;
    Timeframe tf = Timeframe::Minute1;
    if (barCount(id, tf) == 0) tf = m_primary;
    const auto series = visibleSeries(id, tf);
    double low = kNaN;
    for (const auto& candle : series) {
        if (candle.openTime < session.sessionOpen || candle.openTime >= end) continue;
        if (!finite(candle.low)) continue;
        if (!finite(low) || candle.low < low) low = candle.low;
    }
    return finite(low) ? Value::of(low) : Value::missing();
}

Value MarketDataView::highest(InstrumentId id, Timeframe tf, int period, int offset) const
{
    if (period <= 0) return Value::missing();
    const std::size_t count = barCount(id, tf);
    if (count <= static_cast<std::size_t>(offset)) return Value::missing();
    const std::size_t end = count - static_cast<std::size_t>(offset);
    if (end < static_cast<std::size_t>(period)) return Value::missing();
    const auto series = m_store->series(id, tf);
    double high = kNaN;
    for (std::size_t i = end - static_cast<std::size_t>(period); i < end; ++i) {
        if (!finite(series[i].high)) return Value::missing();
        if (!finite(high) || series[i].high > high) high = series[i].high;
    }
    return finite(high) ? Value::of(high) : Value::missing();
}

Value MarketDataView::lowest(InstrumentId id, Timeframe tf, int period, int offset) const
{
    if (period <= 0) return Value::missing();
    const std::size_t count = barCount(id, tf);
    if (count <= static_cast<std::size_t>(offset)) return Value::missing();
    const std::size_t end = count - static_cast<std::size_t>(offset);
    if (end < static_cast<std::size_t>(period)) return Value::missing();
    const auto series = m_store->series(id, tf);
    double low = kNaN;
    for (std::size_t i = end - static_cast<std::size_t>(period); i < end; ++i) {
        if (!finite(series[i].low)) return Value::missing();
        if (!finite(low) || series[i].low < low) low = series[i].low;
    }
    return finite(low) ? Value::of(low) : Value::missing();
}

Value MarketDataView::averageVolume(InstrumentId id, Timeframe tf, int period, int offset) const
{
    if (period <= 0) return Value::missing();
    const std::size_t count = barCount(id, tf);
    if (count <= static_cast<std::size_t>(offset)) return Value::missing();
    const std::size_t end = count - static_cast<std::size_t>(offset);
    if (end < static_cast<std::size_t>(period)) return Value::missing();
    const auto series = m_store->series(id, tf);
    double sum = 0.0;
    std::size_t valid = 0;
    for (std::size_t i = end - static_cast<std::size_t>(period); i < end; ++i) {
        if (finite(series[i].volume)) {
            sum += series[i].volume;
            ++valid;
        }
    }
    return valid ? Value::of(sum / static_cast<double>(valid)) : Value::missing();
}

Value MarketDataView::volumeProfile(InstrumentId id, Timeframe tf, int period, int bins, int kind) const
{
    if (period <= 1 || bins <= 0 || bins > 512) return Value::missing();
    const std::size_t count = barCount(id, tf);
    if (count < static_cast<std::size_t>(period)) return Value::missing();
    const auto series = m_store->series(id, tf);
    const std::size_t begin = count - static_cast<std::size_t>(period);
    double low = kNaN;
    double high = kNaN;
    for (std::size_t i = begin; i < count; ++i) {
        if (!series[i].isValid() || !finite(series[i].volume)) return Value::missing();
        if (!finite(low) || series[i].low < low) low = series[i].low;
        if (!finite(high) || series[i].high > high) high = series[i].high;
    }
    if (!finite(low) || !finite(high)) return Value::missing();
    if (high <= low) return Value::of(low);

    std::vector<double> profile(static_cast<std::size_t>(bins), 0.0);
    const double width = (high - low) / static_cast<double>(bins);
    for (std::size_t i = begin; i < count; ++i) {
        const auto& candle = series[i];
        int first = static_cast<int>((candle.low - low) / width);
        int last = static_cast<int>((candle.high - low) / width);
        first = std::clamp(first, 0, bins - 1);
        last = std::clamp(last, 0, bins - 1);
        const int span = last - first + 1;
        const double perBin = candle.volume / static_cast<double>(span);
        for (int b = first; b <= last; ++b) profile[static_cast<std::size_t>(b)] += perBin;
    }

    if (kind == 0) {
        std::size_t poc = 0;
        for (std::size_t i = 1; i < profile.size(); ++i) {
            if (profile[i] > profile[poc]) poc = i;
        }
        return Value::of(low + (static_cast<double>(poc) + 0.5) * width);
    }

    const double total = std::accumulate(profile.begin(), profile.end(), 0.0);
    if (total <= 0.0) return Value::missing();
    std::vector<std::size_t> order(profile.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        return profile[a] > profile[b];
    });
    std::vector<bool> inValueArea(profile.size(), false);
    double accumulated = 0.0;
    for (std::size_t index : order) {
        inValueArea[index] = true;
        accumulated += profile[index];
        if (accumulated >= total * 0.70) break;
    }
    if (kind == 1) {
        for (std::size_t i = profile.size(); i-- > 0;) {
            if (inValueArea[i]) return Value::of(low + (static_cast<double>(i) + 1.0) * width);
        }
    } else {
        for (std::size_t i = 0; i < profile.size(); ++i) {
            if (inValueArea[i]) return Value::of(low + static_cast<double>(i) * width);
        }
    }
    return Value::missing();
}

} // namespace vc::scanner
