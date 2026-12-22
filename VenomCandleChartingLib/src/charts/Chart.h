#pragma once

#include <cstddef>
#include <cstdint>
#include <algorithm>
#include <atomic>
#include <future>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <type_traits>
#include <vector>
#include <map>
#include <mutex>
#include <unordered_map>

#include "charts/ChartViewport.h"
#include "core/Config.h"
#include "data/Candle.h"
#include "data/CandleBuilder.h"
#include "data/CandleSeries.h"
#include "data/Footprint.h"
#include "data/MarketDataProcessor.h"
#include "data/MarketDataEngine.h"
#include "data/MarketDataCache.h"
#include "data/MarketDataSource.h"
#include "data/Instrument.h"
#include "data/OptionGreeks.h"
#include "data/OptionChain.h"
#include "data/MarketDepth.h"
#include "data/StrikePriceData.h"
#include "data/TimeAndSalesBuffer.h"
#include "data/OptionFlowAnalytics.h"
#include "data/Tick.h"
#include "data/TpoMinuteStore.h"
#include "data/TickClassifier.h"
#include "indicators/api/AnnotationIndicator.h"
#include "indicators/api/IndicatorEngine.h"
#include "indicators/api/IndicatorPane.h"
#include "indicators/api/IndicatorRegistry.h"
#include "indicators/api/OverlayIndicator.h"
#include "utils/Rect.h"

namespace vc {

struct OptionChainDemandState {
    std::function<void(bool, const Instrument&)> callback;
    std::unordered_map<std::uint64_t, Instrument> toolUnderlyings;
};

struct OptionFlowTradeState {
    mutable std::mutex mutex;
    std::deque<OptionFlowTrade> trades;
};

// Public chart facade: market data in, prepared chart state out. It never
// touches GPU resources; renderers consume the series and viewport each frame.
class Chart {
public:
    using FootprintLevel = ::vc::FootprintLevel;
    using Footprint = FootprintLevels;
    explicit Chart(ChartConfig config,
                   std::shared_ptr<MarketDataCache> marketCache = {});
    ~Chart();

    // ---- Market data interface (source agnostic) ----
    void submitTick(const Tick& tick);
    void submitTicks(std::span<const Tick> ticks);
    // Optional shared tick engine. When attached, submitted ticks are also
    // stored asynchronously and fanned out to its timeframe/analytics caches.
    void attachMarketDataEngine(MarketDataEngine* engine) noexcept { m_marketDataEngine = engine; }
    [[nodiscard]] MarketDataEngine* marketDataEngine() noexcept { return m_marketDataEngine; }
    [[nodiscard]] const MarketDataEngine* marketDataEngine() const noexcept { return m_marketDataEngine; }
    void loadHistoricalCandles(std::span<const Candle> candles);
    void loadHistoricalTicks(std::span<const Tick> ticks);
    void setTpoEnabled(bool enabled);
    [[nodiscard]] std::shared_ptr<TpoMinuteStore> tpoMinuteStore() const noexcept
    { return m_tpoStore->load(std::memory_order_acquire); }
    // Replace full timestamped Greeks history or merge partial values at one timestamp.
    void setOptionGreeks(std::span<const OptionGreeks> values) { m_optionGreeks.replace(values); }
    void updateOptionGreeks(const OptionGreeks& values) { m_optionGreeks.update(values); }
    [[nodiscard]] OptionGreeksView optionGreeks() const { return m_optionGreeks.view(); }
    // Broker option-chain updates. The LTP-only route is kept lean for fast
    // quote callbacks; the combined route merges whichever Greeks are present.
    bool updateStrikeLtp(double strikePrice, TimestampNs timestamp, double ltp)
    { return m_strikePriceData.updateLtp(strikePrice, timestamp, ltp); }
    bool updateStrikeData(double strikePrice, TimestampNs timestamp, double ltp,
                          const std::optional<double>& delta = {},
                          const std::optional<double>& gamma = {},
                          const std::optional<double>& theta = {},
                          const std::optional<double>& vega = {},
                          const std::optional<double>& rho = {})
    { return m_strikePriceData.update(strikePrice, timestamp, ltp, delta, gamma, theta, vega, rho); }
    [[nodiscard]] std::optional<StrikePriceQuote> strikeData(double strikePrice) const
    { return m_strikePriceData.at(strikePrice); }
    [[nodiscard]] std::vector<StrikePriceQuote> strikeDataSnapshot() const
    { return m_strikePriceData.snapshot(); }
    void clearStrikeData() { m_strikePriceData.clear(); }
    bool updateOptionQuote(const OptionQuoteUpdate& update) { return m_optionChain->update(update); }
    void registerOptionContracts(std::span<const OptionContractKey> contracts)
    { m_optionChain->registerContracts(contracts); }
    [[nodiscard]] std::vector<OptionContractQuote> optionChainSnapshot(std::string_view underlying,
                                                                        TimestampNs expiry = 0) const
    { return m_optionChain->snapshot(underlying, expiry); }
    [[nodiscard]] std::optional<OptionContractQuote> optionQuote(const OptionContractKey& contract) const
    { return m_optionChain->quote(contract); }
    [[nodiscard]] std::vector<TimestampNs> optionExpiries(std::string_view underlying) const
    { return m_optionChain->expiries(underlying); }
    [[nodiscard]] std::vector<double> optionStrikes(std::string_view underlying, TimestampNs expiry, OptionRight right) const
    { return m_optionChain->strikes(underlying, expiry, right); }
    [[nodiscard]] std::vector<OptionPremiumBar> optionPremiumHistory(const OptionContractKey& contract) const
    { return m_optionChain->premiumHistory(contract); }
    void setOptionPremiumHistory(const OptionContractKey& contract, std::span<const Candle> candles)
    { m_optionChain->setPremiumHistory(contract, candles); }
    void setOptionHistoryRequest(std::function<void(const OptionContractKey&)> callback)
    { m_optionChain->setHistoryRequest(std::move(callback)); }
    void requestOptionHistory(const OptionContractKey& contract) const
    { m_optionChain->requestHistory(contract); }
    bool updateOptionSpot(std::string_view underlying, TimestampNs timestamp, double price)
    { return m_optionChain->updateSpot(underlying, timestamp, price); }
    [[nodiscard]] std::optional<double> optionSpot(std::string_view underlying) const
    { return m_optionChain->spot(underlying); }
    void shareOptionDataWith(const Chart& other) {
        m_optionChain = other.m_optionChain;
        m_optionChainDemand = other.m_optionChainDemand;
        m_optionFlowTradeState = other.m_optionFlowTradeState;
    }
    // Replace the current full multi-price bid/ask depth snapshot. Safe to call
    // from a broker callback thread; indicators consume immutable revisions.
    void updateMarketDepth(std::span<const MarketDepthLevel> levels, TimestampNs timestamp = 0)
    { m_marketDepth.load(std::memory_order_acquire)->replace(levels, timestamp); }
    void setMarketDepthHistoryDirectory(std::filesystem::path directory);
    void loadHistoricalMarketDepthChanges(std::span<const MarketDepthChange> events)
    { m_marketDepth.load(std::memory_order_acquire)->loadHistoricalChanges(events); }
    void setHistoricalMarketDepthTime(TimestampNs timestamp)
    { m_marketDepth.load(std::memory_order_acquire)->restoreAt(timestamp); }
    [[nodiscard]] MarketDepthView marketDepth() const
    { return m_marketDepth.load(std::memory_order_acquire)->view(); }
    void shareMarketDepthWith(const Chart& owner) noexcept
    { m_marketDepth.store(owner.m_marketDepth.load(std::memory_order_acquire), std::memory_order_release); }
    [[nodiscard]] std::vector<Tick> recentTrades(std::size_t limit) const
    { return m_timeAndSales->snapshot(limit); }
    // Broker adapters can feed normalized option executions with optional quote depth.
    void submitOptionFlowTrade(const OptionFlowTrade& trade) {
        std::lock_guard lock(m_optionFlowTradeState->mutex);
        if (m_optionFlowTradeState->trades.size() == 8192) m_optionFlowTradeState->trades.pop_front();
        m_optionFlowTradeState->trades.push_back(trade);
    }
    [[nodiscard]] std::vector<OptionFlowTrade> recentOptionFlowTrades(std::size_t limit = 8192) const {
        std::lock_guard lock(m_optionFlowTradeState->mutex);
        const auto count = std::min(limit, m_optionFlowTradeState->trades.size());
        return {m_optionFlowTradeState->trades.end() - static_cast<std::ptrdiff_t>(count),
                m_optionFlowTradeState->trades.end()};
    }

    // Switch symbol while keeping this Chart, its renderer, indicators, panes,
    // drawings and viewport settings alive. The old candles remain visible
    // until a cached or asynchronously fetched snapshot is ready. Call on the
    // chart-owning thread; MarketDataSource callbacks may run concurrently.
    bool setMarket(std::string symbol, MarketDataSource& source);
    bool setMarket(const Instrument& instrument, MarketDataSource& source);
    void setMarketDataSource(MarketDataSource* source);
    // Set chart identity for an offline historical context without issuing any
    // broker requests or attaching a live market-data source.
    void setHistoricalInstrument(Instrument instrument);
    // Charts with matching market and timeframe can share the owner's raw
    // candle/footprint storage while retaining their own viewport/indicators.
    void shareMarketDataWith(Chart& owner) noexcept;
    [[nodiscard]] bool sharedDataFollower() const noexcept { return m_sharedDataFollower; }
    [[nodiscard]] MarketDataSource* marketDataSource() const noexcept { return m_marketSource; }
    void addInstrument(Instrument instrument) {
        m_instruments.add(instrument);
        if (instrument.symbol == m_activeInstrument.symbol &&
            (m_activeInstrument.exchange.empty() || instrument.exchange == m_activeInstrument.exchange))
            m_activeInstrument = std::move(instrument);
    }
    void addInstruments(std::vector<Instrument> instruments) {
        m_instruments.add(std::move(instruments));
        for (const auto& instrument : m_instruments.all()) {
            if (instrument.symbol == m_activeInstrument.symbol &&
                (m_activeInstrument.exchange.empty() || instrument.exchange == m_activeInstrument.exchange)) {
                m_activeInstrument = instrument;
                break;
            }
        }
    }
    [[nodiscard]] const InstrumentCatalog& instruments() const noexcept { return m_instruments; }
    [[nodiscard]] const Instrument& activeInstrument() const noexcept { return m_activeInstrument; }
    [[nodiscard]] std::uint64_t marketGeneration() const noexcept { return m_marketGeneration; }
    [[nodiscard]] bool marketLoading() const;
    [[nodiscard]] std::string marketError() const;
    [[nodiscard]] MarketDataCache& marketCache() noexcept { return *m_marketCache; }
    void setMarketCacheLimits(MarketCacheLimits limits) { m_marketCache->setLimits(limits); }

    // Drains queued ticks. Call once per frame. Returns true when candles changed.
    bool processPendingData();
    [[nodiscard]] std::size_t pendingTicks() const { return m_processor.pending(); }

    // ---- View state ----
    void setPlotRect(const Rect& plotRect);
    void updateScale();
    void resetView();

    // ---- Indicator API ----
    template <typename T, typename... Args>
    T& addOverlay(Args&&... args)
    {
        static_assert(std::is_base_of_v<OverlayIndicator, T>,
                      "T must derive from OverlayIndicator");
        auto& ptr = m_overlays.emplace_back(
            std::make_unique<T>(std::forward<Args>(args)...));
        if (ptr->usesTicks()) {
            m_hasTickIndicators.store(true, std::memory_order_release);
            ptr->setActiveSymbol(m_config.symbol);
            ptr->seedHistoricalTicks(*m_series, m_historicalTickHistory);
        }
        notifyOptionChainDemandChanged();
        return static_cast<T&>(*ptr);
    }

    template <typename T, typename... Args>
    T& addAnnotation(Args&&... args)
    {
        static_assert(std::is_base_of_v<AnnotationIndicator, T>,
                      "T must derive from AnnotationIndicator");
        auto& ptr = m_annotations.emplace_back(
            std::make_unique<T>(std::forward<Args>(args)...));
        return static_cast<T&>(*ptr);
    }

    // Create a named pane and return a reference to it. Lifetime is owned by Chart.
    IndicatorPane& createPane(std::string_view name);

    // Remove an overlay by index (call after legend returns remove action).
    void removeOverlay(std::size_t index);
    void setOptionChainDemandChanged(std::function<void(bool, const Instrument&)> callback)
    { m_optionChainDemand->callback = std::move(callback); notifyOptionChainDemandChanged(); }
    void setOptionChainToolDemand(std::uint64_t windowId, bool needed, const Instrument& underlying) {
        const auto found = m_optionChainDemand->toolUnderlyings.find(windowId);
        if (!needed) {
            if (found != m_optionChainDemand->toolUnderlyings.end()) {
                m_optionChainDemand->toolUnderlyings.erase(found);
                notifyOptionChainDemandChanged();
            }
            return;
        }
        if (found != m_optionChainDemand->toolUnderlyings.end() && found->second.cacheKey() == underlying.cacheKey()) return;
        m_optionChainDemand->toolUnderlyings[windowId] = underlying;
        notifyOptionChainDemandChanged();
    }

    // Remove one indicator from a pane. An empty pane is removed automatically.
    void removePaneIndicator(std::size_t paneIndex, std::size_t indicatorIndex);

    // Remove a whole pane.
    void removePane(std::size_t paneIndex);

    // Submit compute tasks to the thread pool (call after processPendingData).
    void updateIndicators();

    // Flush thread pool + swap double buffers (call before rendering).
    void commitIndicators();
    IndicatorRegistry& indicatorRegistry() noexcept { return m_indicatorRegistry; }
    [[nodiscard]] const IndicatorRegistry& indicatorRegistry() const noexcept { return m_indicatorRegistry; }
    bool addRegisteredIndicator(std::string_view name);
    bool saveIndicatorTemplate(const std::filesystem::path& path) const;
    bool loadIndicatorTemplate(const std::filesystem::path& path);

    // Switch timeframe: clears all candle data, resets the builder.
    // The caller is responsible for re-seeding history afterwards.
    void setTimeframe(Timeframe tf);
    bool setAggregationTimeframe(AggregationTimeframe timeframe);

    // ---- Accessors ----
    [[nodiscard]] const ChartConfig&    config()      const noexcept { return m_config;   }
    [[nodiscard]] const CandleSeries&   series()      const noexcept { return *m_series;   }
    [[nodiscard]] const Footprint* footprint(TimestampNs candleTime) const noexcept;
    [[nodiscard]] FootprintView footprintView() const noexcept { return FootprintView(*m_footprints, *m_footprintRevision); }
    void recordHistoricalFootprintTick(const Tick& tick);
    void requestHistoricalFootprints(std::size_t firstCandle, std::size_t lastCandle);
    void setFootprintSettings(std::size_t levels, std::size_t minTicks, std::size_t maxTicks) noexcept {
        const auto nextLevels = std::clamp<std::size_t>(levels, 1, 100);
        const auto nextMin = std::max<std::size_t>(1, minTicks);
        const auto nextMax = std::max(nextMin, maxTicks);
        if (nextLevels != m_footprintMaxLevels || nextMin != m_footprintMinTicks || nextMax != m_footprintMaxTicks) {
            m_footprintMaxLevels = nextLevels;
            m_footprintMinTicks = nextMin;
            m_footprintMaxTicks = nextMax;
            ++*m_footprintRevision;
        }
    }
    [[nodiscard]] const ChartViewport&  viewport()    const noexcept { return m_viewport; }
    [[nodiscard]] ChartViewport&        viewport()    noexcept       { return m_viewport; }

    [[nodiscard]] std::vector<std::unique_ptr<OverlayIndicator>>&           overlays()     noexcept       { return m_overlays;     }
    [[nodiscard]] const std::vector<std::unique_ptr<OverlayIndicator>>&    overlays()     const noexcept { return m_overlays;     }
    [[nodiscard]] const std::vector<std::unique_ptr<AnnotationIndicator>>& annotations()  const noexcept { return m_annotations;  }
    [[nodiscard]] std::vector<IndicatorPane>&                               panes()        noexcept       { return m_panes;        }
    [[nodiscard]] const std::vector<IndicatorPane>&                         panes()        const noexcept { return m_panes;        }

private:
    void notifyOptionChainDemandChanged();
    bool syncAggregationCandles();
    bool applyMarketUpdates();
    struct MarketSwitchState;
    using TpoStoreSlot = std::atomic<std::shared_ptr<TpoMinuteStore>>;
    std::shared_ptr<TpoStoreSlot> m_tpoStore = std::make_shared<TpoStoreSlot>();
    std::uint64_t m_tpoGeneration = 0;
    std::string m_tpoSymbol;
    Timeframe m_tpoTimeframe;
    MarketDataSource* m_tpoSource = nullptr;
    ChartConfig          m_config;
    std::shared_ptr<FootprintMap> m_footprints = std::make_shared<FootprintMap>();
    mutable std::mutex m_indicatorTickMutex;
    std::atomic<bool> m_hasTickIndicators{false};
    std::vector<Tick> m_pendingIndicatorTicks;
    std::vector<Tick> m_historicalTickHistory;
    std::shared_ptr<std::vector<Tick>> m_indicatorTickBatch = std::make_shared<std::vector<Tick>>();
    std::shared_ptr<std::uint64_t> m_footprintRevision = std::make_shared<std::uint64_t>(0);
    std::size_t m_footprintMaxLevels = 10;
    std::size_t m_footprintMinTicks = 1, m_footprintMaxTicks = 1;
    using FootprintBatch = std::vector<std::pair<TimestampNs, Footprint>>;
    std::future<std::pair<std::uint64_t, FootprintBatch>> m_footprintJob;
    std::uint64_t m_footprintGeneration = 0;
    double m_lastFootprintPrice = 0.0;
    TradeSide m_lastFootprintSide = TradeSide::Unknown;
    std::shared_ptr<CandleSeries> m_series;
    std::shared_ptr<TimeAndSalesBuffer> m_timeAndSales = std::make_shared<TimeAndSalesBuffer>();
    TickClassifier m_timeAndSalesClassifier;
    std::shared_ptr<OptionFlowTradeState> m_optionFlowTradeState = std::make_shared<OptionFlowTradeState>();
    OptionGreeksSeries   m_optionGreeks;
    StrikePriceData      m_strikePriceData;
    std::shared_ptr<OptionChain> m_optionChain = std::make_shared<OptionChain>();
    std::atomic<std::shared_ptr<MarketDepthBook>> m_marketDepth{std::make_shared<MarketDepthBook>()};
    std::filesystem::path m_marketDepthHistoryDirectory;
    CandleBuilder        m_builder;
    MarketDataProcessor  m_processor;
    MarketDataEngine*    m_marketDataEngine = nullptr; // non-owning
    std::optional<AggregationTimeframe> m_activeAggregation;
    std::uint64_t m_lastAggregationRevision = 0;
    ChartViewport        m_viewport;

    IndicatorEngine                              m_indicatorEngine;
    IndicatorRegistry                            m_indicatorRegistry;
    std::vector<std::unique_ptr<OverlayIndicator>>    m_overlays;
    std::shared_ptr<OptionChainDemandState> m_optionChainDemand = std::make_shared<OptionChainDemandState>();
    std::vector<std::unique_ptr<AnnotationIndicator>> m_annotations;
    std::vector<IndicatorPane>                        m_panes;
    std::shared_ptr<MarketSwitchState> m_marketSwitch;
    std::shared_ptr<MarketDataCache> m_marketCache;
    MarketDataSource* m_marketSource = nullptr; // non-owning; provider must outlive active subscription
    InstrumentCatalog m_instruments;
    Instrument m_activeInstrument;
    std::uint64_t m_marketGeneration = 0;
    std::uint64_t m_displayedMarketGeneration = 0;
    bool m_sharedDataFollower = false;
};

} // namespace vc
