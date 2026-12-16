#pragma once

#include "venom/scanner/market_data.h"
#include "venom/scanner/options.h"
#include "venom/scanner/subscriptions.h"
#include "venom/scanner/universe.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace vc::scanner {

struct RequestQuota {
    std::size_t perSecond = 0;
    std::size_t perMinute = 0;
    std::size_t maxConcurrent = 0;
};

// Host-configured REST gate with independent global and endpoint quotas.
// A zero field means that dimension is unlimited. Configure at least one
// global rate limit; an all-zero global quota rejects every request.
class BrokerRequestScheduler {
public:
    explicit BrokerRequestScheduler(RequestQuota globalQuota = {});
    void setEndpointQuota(std::string endpoint, RequestQuota quota);
    [[nodiscard]] bool tryAcquire(std::string_view endpoint, TimestampNs now);
    void release(std::string_view endpoint);

private:
    struct Window { std::deque<TimestampNs> recent; std::size_t active = 0; };
    [[nodiscard]] static bool available(Window& window, RequestQuota quota, TimestampNs now);
    mutable std::mutex m_mutex;
    RequestQuota m_globalQuota;
    Window m_global;
    std::unordered_map<std::string, RequestQuota> m_endpointQuotas;
    std::unordered_map<std::string, Window> m_endpointWindows;
};

struct GexRequestPlan {
    InstrumentId underlying = kInvalidInstrument;
    double spot = kNaN;
    double strikeStep = kNaN;
    double minStrike = kNaN;
    double maxStrike = kNaN;
    std::size_t strikesEachSide = 5;
    double priority = 0.0;
};

// Plans one option-chain fetch per supported underlying, rather than one
// request per strike. The adapter applies BrokerRequestScheduler before I/O.
[[nodiscard]] std::vector<GexRequestPlan> planGexRequests(
    const Universe& universe,
    const MarketDataStore& market,
    double strikeStep,
    std::size_t strikesEachSide = 5,
    const std::unordered_map<InstrumentId, double>& priority = {});

enum class GexSign : std::uint8_t { Positive = 0, Negative = 1 };

struct GexLevel {
    InstrumentId underlying = kInvalidInstrument;
    double strike = kNaN;
    double exposure = kNaN;
    GexSign sign = GexSign::Positive;
    TimestampNs timestamp = kNoTimestamp;
};

struct GexConfig {
    double contractMultiplier = 1.0;
    double exposureScale = 0.01;
};

// Computes topN positive and topN negative strike concentrations per
// underlying. Convention: calls contribute positive exposure, puts negative.
[[nodiscard]] std::vector<GexLevel> gexLevels(
    const Universe& universe,
    std::size_t topN,
    const OptionsData& options,
    const MarketDataStore& market,
    GexConfig config = {},
    TimestampNs asOf = kNoTimestamp);

struct ClassifiedTrade {
    Trade trade;
    DataStatus classification = DataStatus::Unknown;
};

// Applies reliable supplied side, quote test, then tick rule. Unknown stays
// unknown when the evidence cannot classify the execution.
class TradeClassifier {
public:
    [[nodiscard]] ClassifiedTrade classify(Trade trade,
                                            const MarketSnapshot& quote,
                                            const Trade* previous = nullptr) const;
};

struct OrderflowSnapshot {
    InstrumentId instrument = kInvalidInstrument;
    double buyVolume = 0.0;
    double sellVolume = 0.0;
    double unknownVolume = 0.0;
    double baselineBuyVolume = 0.0;
    double baselineSellVolume = 0.0;
    bool hasVolumeBaseline = false;
    double delta = 0.0;
    double firstPrice = kNaN;
    double lastPrice = kNaN;
    std::size_t executions = 0;
    TimestampNs timestamp = kNoTimestamp;
};

class OrderflowAnalyticsEngine {
public:
    explicit OrderflowAnalyticsEngine(std::size_t historyCapacity = 512);
    void ingest(InstrumentId id, Trade trade, const MarketSnapshot& quote);
    void ingest(MarketDataStore& store, InstrumentId id, Trade trade,
                const MarketSnapshot& quote);
    [[nodiscard]] OrderflowSnapshot latest(InstrumentId id,
                                           std::size_t lookback = 64) const;
    [[nodiscard]] std::vector<Trade> history(InstrumentId id) const;

private:
    struct State { std::deque<Trade> trades; Trade previous; bool hasPrevious = false; };
    std::size_t m_capacity;
    TradeClassifier m_classifier;
    mutable std::mutex m_mutex;
    std::unordered_map<InstrumentId, State> m_states;
};

enum class MarketLevelKind : std::uint8_t { GexPositive, GexNegative, Vwap, Custom };

struct MarketLevel {
    InstrumentId instrument = kInvalidInstrument;
    double price = kNaN;
    MarketLevelKind kind = MarketLevelKind::Custom;
    double strength = 0.0;
    TimestampNs timestamp = kNoTimestamp;
};

[[nodiscard]] std::vector<MarketLevel> vwapLevels(const Universe& universe,
                                                   const MarketDataStore& market);
[[nodiscard]] std::vector<MarketLevel> marketLevels(std::span<const GexLevel> gex,
                                                     std::span<const MarketLevel> vwap = {});

struct AbsorptionConfig {
    std::size_t lookbackTrades = 64;
    std::size_t minimumExecutions = 8;
    double minimumAggressiveVolume = 1.0;
    double minimumRelativeVolumeRatio = 1.5;
    double maxPriceDisplacementPct = 0.001;
    double levelDistancePct = 0.002;
};

struct AbsorptionSignal {
    InstrumentId instrument = kInvalidInstrument;
    TradeSide absorbedSide = TradeSide::Unknown; // Sell=buyers absorbing; Buy=sellers absorbing.
    double referenceLevel = kNaN;
    double aggressiveBuyVolume = 0.0;
    double aggressiveSellVolume = 0.0;
    double priceDisplacementPct = kNaN;
    double confidence = 0.0;
    TimestampNs timestamp = kNoTimestamp;
};

class AbsorptionDetectionEngine {
public:
    explicit AbsorptionDetectionEngine(AbsorptionConfig config = {});
    [[nodiscard]] std::vector<AbsorptionSignal> isAbsorption(
        const Universe& universe,
        const MarketDataStore& market,
        const OrderflowAnalyticsEngine& orderflow,
        std::span<const MarketLevel> levels) const;

private:
    AbsorptionConfig m_config;
};

} // namespace vc::scanner
