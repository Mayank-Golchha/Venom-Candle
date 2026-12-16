#include "venom/scanner/realtime.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_map>

namespace vc::scanner {
namespace {
constexpr TimestampNs kSecond = 1'000'000'000LL;
constexpr TimestampNs kMinute = 60 * kSecond;

double spotOf(const MarketDataStore& market, InstrumentId id)
{
    if (id >= market.size()) return kNaN;
    const auto& snap = market.snapshot(id);
    if (finite(snap.last)) return snap.last;
    if (finite(snap.close)) return snap.close;
    return kNaN;
}
}

BrokerRequestScheduler::BrokerRequestScheduler(RequestQuota quota) : m_globalQuota(quota) {}

void BrokerRequestScheduler::setEndpointQuota(std::string endpoint, RequestQuota quota)
{
    std::lock_guard lock(m_mutex);
    m_endpointQuotas[std::move(endpoint)] = quota;
}

bool BrokerRequestScheduler::available(Window& window, RequestQuota quota, TimestampNs now)
{
    while (!window.recent.empty() && now - window.recent.front() >= kMinute)
        window.recent.pop_front();
    if (quota.maxConcurrent > 0 && window.active >= quota.maxConcurrent) return false;
    if (quota.perMinute > 0 && window.recent.size() >= quota.perMinute) return false;
    if (quota.perSecond > 0) {
        const auto inSecond = std::count_if(window.recent.begin(), window.recent.end(),
            [now](TimestampNs t) { return now - t < kSecond; });
        if (static_cast<std::size_t>(inSecond) >= quota.perSecond) return false;
    }
    return true;
}

bool BrokerRequestScheduler::tryAcquire(std::string_view endpoint, TimestampNs now)
{
    std::lock_guard lock(m_mutex);
    if (m_globalQuota.perSecond == 0 && m_globalQuota.perMinute == 0) return false;
    auto endpointName = std::string(endpoint);
    auto quotaIt = m_endpointQuotas.find(endpointName);
    Window* endpointWindow = nullptr;
    if (quotaIt != m_endpointQuotas.end()) {
        endpointWindow = &m_endpointWindows[endpointName];
        if (!available(*endpointWindow, quotaIt->second, now)) return false;
    }
    if (!available(m_global, m_globalQuota, now)) return false;
    m_global.recent.push_back(now);
    ++m_global.active;
    if (endpointWindow) {
        endpointWindow->recent.push_back(now);
        ++endpointWindow->active;
    }
    return true;
}

void BrokerRequestScheduler::release(std::string_view endpoint)
{
    std::lock_guard lock(m_mutex);
    if (m_global.active > 0) --m_global.active;
    auto it = m_endpointWindows.find(std::string(endpoint));
    if (it != m_endpointWindows.end() && it->second.active > 0) --it->second.active;
}

std::vector<GexRequestPlan> planGexRequests(
    const Universe& universe, const MarketDataStore& market, double strikeStep,
    std::size_t strikesEachSide,
    const std::unordered_map<InstrumentId, double>& priorities)
{
    std::vector<GexRequestPlan> out;
    if (!finite(strikeStep) || strikeStep <= 0.0) return out;
    for (InstrumentId id : universe.ids()) {
        if (id >= market.size() || !market.instrument(id).supportsOptions) continue;
        const double spot = spotOf(market, id);
        if (!finite(spot) || spot <= 0.0) continue;
        const double atm = std::round(spot / strikeStep) * strikeStep;
        auto it = priorities.find(id);
        out.push_back({id, spot, strikeStep,
                       atm - static_cast<double>(strikesEachSide) * strikeStep,
                       atm + static_cast<double>(strikesEachSide) * strikeStep,
                       strikesEachSide, it == priorities.end() ? 0.0 : it->second});
    }
    std::stable_sort(out.begin(), out.end(), [](const auto& a, const auto& b) {
        return a.priority > b.priority;
    });
    return out;
}

std::vector<GexLevel> gexLevels(const Universe& universe, std::size_t topN,
                                const OptionsData& options, const MarketDataStore& market,
                                GexConfig config, TimestampNs asOf)
{
    std::vector<GexLevel> result;
    if (topN == 0) return result;
    for (InstrumentId underlying : universe.ids()) {
        if (underlying >= market.size()) continue;
        const double spot = spotOf(market, underlying);
        if (!finite(spot)) continue;
        const auto& instrument = market.instrument(underlying);
        const double multiplier = finite(config.contractMultiplier) && config.contractMultiplier > 0.0
            ? config.contractMultiplier : instrument.contractMultiplier;
        std::unordered_map<double, double> byStrike;
        std::unordered_map<double, TimestampNs> timestamps;
        for (InstrumentId optionId : options.underlyingContracts(underlying)) {
            const auto* contract = options.contract(optionId);
            if (!contract || !finite(contract->strike) || !finite(contract->gamma) ||
                !finite(contract->openInterest) || contract->openInterest < 0.0 ||
                (asOf != kNoTimestamp && contract->timestamp != kNoTimestamp && contract->timestamp > asOf)) continue;
            if (contract->right != OptionRight::Call && contract->right != OptionRight::Put) continue;
            const double sign = contract->right == OptionRight::Call ? 1.0 : -1.0;
            byStrike[contract->strike] += sign * contract->gamma * contract->openInterest *
                                         spot * spot * config.exposureScale * multiplier;
            timestamps[contract->strike] = std::max(timestamps[contract->strike], contract->timestamp);
        }
        std::vector<GexLevel> positive, negative;
        for (const auto& [strike, exposure] : byStrike) {
            if (!finite(exposure) || exposure == 0.0) continue;
            GexLevel level{underlying, strike, exposure,
                           exposure > 0.0 ? GexSign::Positive : GexSign::Negative,
                           timestamps[strike]};
            (exposure > 0.0 ? positive : negative).push_back(level);
        }
        auto strongest = [](const GexLevel& a, const GexLevel& b) {
            return std::abs(a.exposure) > std::abs(b.exposure);
        };
        std::sort(positive.begin(), positive.end(), strongest);
        std::sort(negative.begin(), negative.end(), strongest);
        result.insert(result.end(), positive.begin(), positive.begin() + std::min(topN, positive.size()));
        result.insert(result.end(), negative.begin(), negative.begin() + std::min(topN, negative.size()));
    }
    return result;
}

ClassifiedTrade TradeClassifier::classify(Trade trade, const MarketSnapshot& quote,
                                         const Trade* previous) const
{
    if (trade.side != TradeSide::Unknown) return {trade, DataStatus::Actual};
    if (finite(quote.bid) && finite(quote.ask) && quote.bid <= quote.ask) {
        if (trade.price >= quote.ask) { trade.side = TradeSide::Buy; return {trade, DataStatus::Actual}; }
        if (trade.price <= quote.bid) { trade.side = TradeSide::Sell; return {trade, DataStatus::Actual}; }
    }
    if (previous && finite(previous->price)) {
        if (trade.price > previous->price) { trade.side = TradeSide::Buy; return {trade, DataStatus::Estimated}; }
        if (trade.price < previous->price) { trade.side = TradeSide::Sell; return {trade, DataStatus::Estimated}; }
    }
    return {trade, DataStatus::Unknown};
}

OrderflowAnalyticsEngine::OrderflowAnalyticsEngine(std::size_t capacity)
    : m_capacity(std::max<std::size_t>(1, capacity)) {}

void OrderflowAnalyticsEngine::ingest(InstrumentId id, Trade trade, const MarketSnapshot& quote)
{
    std::lock_guard lock(m_mutex);
    auto& state = m_states[id];
    auto classified = m_classifier.classify(trade, quote, state.hasPrevious ? &state.previous : nullptr);
    trade = classified.trade;
    state.previous = trade;
    state.hasPrevious = true;
    state.trades.push_back(trade);
    while (state.trades.size() > m_capacity) state.trades.pop_front();
}

void OrderflowAnalyticsEngine::ingest(MarketDataStore& store, InstrumentId id, Trade trade,
                                      const MarketSnapshot& quote)
{
    std::lock_guard lock(m_mutex);
    auto& state = m_states[id];
    trade = m_classifier.classify(trade, quote,
        state.hasPrevious ? &state.previous : nullptr).trade;
    state.previous = trade;
    state.hasPrevious = true;
    state.trades.push_back(trade);
    while (state.trades.size() > m_capacity) state.trades.pop_front();
    store.appendTrade(id, trade);
}

OrderflowSnapshot OrderflowAnalyticsEngine::latest(InstrumentId id, std::size_t lookback) const
{
    std::lock_guard lock(m_mutex);
    OrderflowSnapshot out;
    out.instrument = id;
    auto it = m_states.find(id);
    if (it == m_states.end() || it->second.trades.empty()) return out;
    const auto& trades = it->second.trades;
    const std::size_t currentStart = trades.size() > lookback ? trades.size() - lookback : 0;
    const std::size_t currentCount = trades.size() - currentStart;
    const std::size_t baselineStart = currentStart >= currentCount ? currentStart - currentCount : 0;
    out.hasVolumeBaseline = currentStart >= currentCount && currentCount > 0;
    out.executions = currentCount;
    out.firstPrice = trades[currentStart].price;
    for (std::size_t i = currentStart; i < trades.size(); ++i) {
        const auto& trade = trades[i];
        if (finite(trade.quantity)) {
            if (trade.side == TradeSide::Buy) out.buyVolume += trade.quantity;
            else if (trade.side == TradeSide::Sell) out.sellVolume += trade.quantity;
            else out.unknownVolume += trade.quantity;
        }
        out.lastPrice = trade.price;
        out.timestamp = std::max(out.timestamp, trade.timestamp);
    }
    if (out.hasVolumeBaseline) {
        for (std::size_t i = baselineStart; i < currentStart; ++i) {
            const auto& trade = trades[i];
            if (!finite(trade.quantity)) continue;
            if (trade.side == TradeSide::Buy) out.baselineBuyVolume += trade.quantity;
            else if (trade.side == TradeSide::Sell) out.baselineSellVolume += trade.quantity;
        }
    }
    out.delta = out.buyVolume - out.sellVolume;
    return out;
}

std::vector<Trade> OrderflowAnalyticsEngine::history(InstrumentId id) const
{
    std::lock_guard lock(m_mutex);
    std::vector<Trade> out;
    auto it = m_states.find(id);
    if (it != m_states.end()) out.assign(it->second.trades.begin(), it->second.trades.end());
    return out;
}

std::vector<MarketLevel> vwapLevels(const Universe& universe, const MarketDataStore& market)
{
    std::vector<MarketLevel> out;
    for (InstrumentId id : universe.ids()) {
        if (id >= market.size()) continue;
        const auto& snap = market.snapshot(id);
        if (finite(snap.vwap)) out.push_back({id, snap.vwap, MarketLevelKind::Vwap, 1.0, snap.timestamp});
    }
    return out;
}

std::vector<MarketLevel> marketLevels(std::span<const GexLevel> gex,
                                      std::span<const MarketLevel> vwap)
{
    std::vector<MarketLevel> out(vwap.begin(), vwap.end());
    out.reserve(out.size() + gex.size());
    for (const auto& level : gex) {
        out.push_back({level.underlying, level.strike,
                       level.sign == GexSign::Positive ? MarketLevelKind::GexPositive : MarketLevelKind::GexNegative,
                       std::abs(level.exposure), level.timestamp});
    }
    return out;
}

AbsorptionDetectionEngine::AbsorptionDetectionEngine(AbsorptionConfig config) : m_config(config) {}

std::vector<AbsorptionSignal> AbsorptionDetectionEngine::isAbsorption(
    const Universe& universe, const MarketDataStore& market,
    const OrderflowAnalyticsEngine& orderflow, std::span<const MarketLevel> levels) const
{
    std::vector<AbsorptionSignal> out;
    for (InstrumentId id : universe.ids()) {
        if (id >= market.size()) continue;
        const auto flow = orderflow.latest(id, m_config.lookbackTrades);
        if (flow.executions < m_config.minimumExecutions) continue;
        const double price = spotOf(market, id);
        if (!finite(price) || !finite(flow.firstPrice) || !finite(flow.lastPrice)) continue;
        const double directionalMove = (flow.lastPrice - flow.firstPrice) /
                                       std::max(std::abs(flow.firstPrice), 1e-12);
        const double displacement = std::abs(directionalMove);
        if (displacement > m_config.maxPriceDisplacementPct) continue;
        if (!flow.hasVolumeBaseline) continue;
        const bool sellPressure = flow.sellVolume > flow.buyVolume &&
                                  flow.sellVolume >= m_config.minimumAggressiveVolume &&
                                  flow.baselineSellVolume > 0.0 &&
                                  flow.sellVolume / flow.baselineSellVolume >= m_config.minimumRelativeVolumeRatio;
        const bool buyPressure = flow.buyVolume > flow.sellVolume &&
                                 flow.buyVolume >= m_config.minimumAggressiveVolume &&
                                 flow.baselineBuyVolume > 0.0 &&
                                 flow.buyVolume / flow.baselineBuyVolume >= m_config.minimumRelativeVolumeRatio;
        // Selling that is still driving price down is not bullish absorption;
        // buying that is still driving price up is not bearish absorption.
        if ((sellPressure && directionalMove < -m_config.maxPriceDisplacementPct) ||
            (buyPressure && directionalMove > m_config.maxPriceDisplacementPct) ||
            (!sellPressure && !buyPressure)) continue;
        const TradeSide absorbed = sellPressure ? TradeSide::Sell : TradeSide::Buy;
        const MarketLevel* nearest = nullptr;
        double nearestDistance = std::numeric_limits<double>::infinity();
        for (const auto& level : levels) {
            if (level.instrument != id || !finite(level.price) || level.price <= 0.0) continue;
            if (level.kind == MarketLevelKind::GexPositive && !sellPressure) continue;
            if (level.kind == MarketLevelKind::GexNegative && !buyPressure) continue;
            const double distance = std::abs(price - level.price) / level.price;
            if (distance <= m_config.levelDistancePct && distance < nearestDistance) {
                nearest = &level;
                nearestDistance = distance;
            }
        }
        if (!nearest) continue;
        const double total = flow.buyVolume + flow.sellVolume;
        const double confidence = total > 0.0
            ? std::clamp(((sellPressure ? flow.sellVolume : flow.buyVolume) / total) *
                         (1.0 - displacement / std::max(m_config.maxPriceDisplacementPct, 1e-12)), 0.0, 1.0)
            : 0.0;
        out.push_back({id, absorbed, nearest->price, flow.buyVolume, flow.sellVolume,
                       displacement, confidence, flow.timestamp});
    }
    return out;
}

} // namespace vc::scanner
