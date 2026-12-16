#pragma once

#include "venom/scanner/types.h"

#include <array>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace vc::scanner {

// Owns the externally supplied market data. The scanner never downloads or
// mutates this data. Instrument ids are dense indices, which keeps all hot
// loops contiguous and cache friendly.
class MarketDataStore {
public:
    MarketDataStore() = default;

    void reserve(std::size_t count);
    InstrumentId addInstrument(InstrumentInfo info);
    [[nodiscard]] std::size_t size() const noexcept { return m_data.size(); }
    [[nodiscard]] bool empty() const noexcept { return m_data.empty(); }

    [[nodiscard]] const InstrumentInfo& instrument(InstrumentId id) const;
    [[nodiscard]] std::vector<const InstrumentInfo*> instruments() const;
    [[nodiscard]] InstrumentId findSymbol(std::string_view symbol,
                                          std::string_view exchange = {}) const;

    void setSnapshot(InstrumentId id, MarketSnapshot snapshot);
    [[nodiscard]] const MarketSnapshot& snapshot(InstrumentId id) const;

    void setSeries(InstrumentId id, Timeframe tf, std::vector<Candle> candles);
    void appendBar(InstrumentId id, Timeframe tf, Candle candle);
    [[nodiscard]] std::span<const Candle> series(InstrumentId id, Timeframe tf) const;

    void setTrades(InstrumentId id, std::vector<Trade> trades);
    void appendTrade(InstrumentId id, Trade trade);
    [[nodiscard]] std::span<const Trade> trades(InstrumentId id) const;

    void setOrderBook(InstrumentId id, OrderBook book);
    void setOrderBookHistory(InstrumentId id, std::vector<OrderBook> books);
    [[nodiscard]] const OrderBook* orderBook(InstrumentId id) const noexcept;
    [[nodiscard]] std::span<const OrderBook> orderBookHistory(InstrumentId id) const;

    void setSession(SessionInfo session);
    [[nodiscard]] const SessionInfo& session() const noexcept { return m_session; }

    // Incremental updates: the revision changes whenever data for an
    // instrument changes. IncrementalScanner uses these counters to avoid
    // recalculating untouched instruments.
    [[nodiscard]] std::uint64_t revision() const noexcept { return m_revision; }
    [[nodiscard]] std::uint64_t instrumentRevision(InstrumentId id) const;

    void clear();

private:
    struct InstrumentData {
        InstrumentInfo info;
        MarketSnapshot snapshot;
        std::array<std::vector<Candle>, kTimeframeCount> series;
        std::vector<Trade> trades;
        std::vector<OrderBook> bookHistory;
        OrderBook book;
        bool hasBook = false;
        std::uint64_t revision = 0;
    };

    void touch(InstrumentData& data) noexcept;
    [[nodiscard]] const InstrumentData& at(InstrumentId id) const;

    std::vector<InstrumentData> m_data;
    std::unordered_map<std::string, InstrumentId> m_symbolIndex;
    SessionInfo m_session;
    std::uint64_t m_revision = 0;
};

// A read-only view over a MarketDataStore at a specific evaluation time.
// `asOf == 0` means "latest supplied data". Historical scans create one view
// per bar without copying candle arrays.
class MarketDataView {
public:
    MarketDataView(const MarketDataStore& store,
                   TimestampNs asOf = kNoTimestamp,
                   std::size_t warmupBars = 0,
                   Timeframe primaryTimeframe = Timeframe::Day1);

    [[nodiscard]] const MarketDataStore& store() const noexcept { return *m_store; }
    [[nodiscard]] TimestampNs asOf() const noexcept { return m_asOf; }
    [[nodiscard]] std::size_t warmupBars() const noexcept { return m_warmupBars; }
    [[nodiscard]] Timeframe primaryTimeframe() const noexcept { return m_primary; }

    [[nodiscard]] std::size_t size() const noexcept { return m_store->size(); }
    [[nodiscard]] const InstrumentInfo& instrument(InstrumentId id) const { return m_store->instrument(id); }
    [[nodiscard]] const MarketSnapshot& snapshot(InstrumentId id) const { return m_store->snapshot(id); }
    [[nodiscard]] std::span<const Trade> trades(InstrumentId id) const { return m_store->trades(id); }
    [[nodiscard]] const OrderBook* orderBook(InstrumentId id) const noexcept { return m_store->orderBook(id); }
    [[nodiscard]] std::span<const OrderBook> orderBookHistory(InstrumentId id) const { return m_store->orderBookHistory(id); }
    [[nodiscard]] const SessionInfo& session() const noexcept { return m_store->session(); }

    [[nodiscard]] std::size_t barCount(InstrumentId id, Timeframe tf) const;
    [[nodiscard]] std::span<const Candle> visibleSeries(InstrumentId id, Timeframe tf) const;
    [[nodiscard]] const Candle* bar(InstrumentId id, Timeframe tf, int offset = 0) const;
    [[nodiscard]] bool meetsWarmup(InstrumentId id, Timeframe tf) const;

    // Resolves a market field with explicit missing-value semantics. `offset`
    // is a bar offset (0 = current, 1 = previous close/bar).
    [[nodiscard]] Value marketValue(InstrumentId id, MarketField field, int offset = 0) const;
    [[nodiscard]] Value marketValue(InstrumentId id, MarketField field, int offset,
                                    Timeframe timeframe) const;

    // Tick / trade derived values over a caller supplied lookback window.
    [[nodiscard]] Value priceVelocity(InstrumentId id, DurationNs window) const;
    [[nodiscard]] Value tickMomentum(InstrumentId id, DurationNs window) const;
    [[nodiscard]] Value shortTermVolatility(InstrumentId id, DurationNs window) const;
    [[nodiscard]] Value tradeImbalance(InstrumentId id, DurationNs window) const;
    [[nodiscard]] Value cumulativeDelta(InstrumentId id, DurationNs window) const;
    [[nodiscard]] Value largeTradeRatio(InstrumentId id, DurationNs window, double multiplier = 3.0) const;
    [[nodiscard]] Value depthImbalance(InstrumentId id) const;
    [[nodiscard]] Value spreadWidening(InstrumentId id, DurationNs window) const;
    [[nodiscard]] Value liquidityDisappearance(InstrumentId id, DurationNs window) const;
    [[nodiscard]] Value tradeFrequency(InstrumentId id, DurationNs window) const;
    [[nodiscard]] Value avgTradeSize(InstrumentId id, DurationNs window) const;

    [[nodiscard]] Value openingRangeHigh(InstrumentId id, int minutes) const;
    [[nodiscard]] Value openingRangeLow(InstrumentId id, int minutes) const;
    [[nodiscard]] Value highest(InstrumentId id, Timeframe tf, int period, int offset = 0) const;
    [[nodiscard]] Value lowest(InstrumentId id, Timeframe tf, int period, int offset = 0) const;
    [[nodiscard]] Value averageVolume(InstrumentId id, Timeframe tf, int period, int offset = 1) const;
    [[nodiscard]] Value volumeProfile(InstrumentId id, Timeframe tf, int period, int bins,
                                      int kind /*0=POC, 1=VAH, 2=VAL*/) const;

private:
    void ensureCounts() const;
    [[nodiscard]] std::size_t localTimeMinutes(TimestampNs timestamp) const;
    [[nodiscard]] std::span<const Trade> windowTrades(InstrumentId id, DurationNs window) const;

    const MarketDataStore* m_store = nullptr;
    TimestampNs m_asOf = kNoTimestamp;
    std::size_t m_warmupBars = 0;
    Timeframe m_primary = Timeframe::Day1;
    mutable bool m_countsReady = false;
    mutable std::mutex m_countsMutex;
    mutable std::vector<std::array<std::uint32_t, kTimeframeCount>> m_counts;
};

} // namespace vc::scanner
