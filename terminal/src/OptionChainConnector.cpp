#include "OptionChainConnector.h"

#include "charts/Chart.h"
#include "ui/tools/OptionIndexChoices.h"
#include "utils/Log.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <map>
#include <vector>

namespace vc::terminal {
namespace {

std::string underlyingRoot(std::string_view symbol)
{
    std::string root = normalizeOptionIndexName(symbol);
    if (root == "NIFTY50") return "NIFTY";
    if (root == "NIFTYBANK") return "BANKNIFTY";
    if (root == "BSESENSEX") return "SENSEX";
    if (root == "NIFTYFIN" || root == "NIFTYFINANCIALSERVICES") return "FINNIFTY";
    return root;
}

std::vector<brokers::OptionInstrument> nearestContracts(
    std::vector<brokers::OptionInstrument> instruments, std::size_t budget,
    const std::map<std::string, double>& spotPrices)
{
    const auto now = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    std::map<std::string, std::vector<brokers::OptionInstrument>> groups;
    for (auto& option : instruments) {
        if (option.expiry < now || option.strike <= 0.0 || option.underlying.symbol.empty()) continue;
        groups[option.underlying.cacheKey()].push_back(std::move(option));
    }

    std::vector<std::vector<brokers::OptionInstrument>> candidates;
    candidates.reserve(groups.size() * 3);
    for (auto& [key, group] : groups) {
        std::map<vc::TimestampNs, std::map<double, std::vector<brokers::OptionInstrument>>> byExpiry;
        for (auto& option : group) byExpiry[option.expiry][option.strike].push_back(std::move(option));
        std::size_t expiryCount = 0;
        for (auto& [expiry, byStrike] : byExpiry) {
            (void)expiry;
            if (expiryCount++ >= 3) break;
            if (byStrike.empty()) continue;
            std::vector<double> strikes;
            strikes.reserve(byStrike.size());
            for (const auto& [strike, contracts] : byStrike) { (void)contracts; strikes.push_back(strike); }
            auto center = static_cast<std::ptrdiff_t>((strikes.size() - 1) / 2);
            if (const auto spot = spotPrices.find(key); spot != spotPrices.end()) {
                const auto above = std::lower_bound(strikes.begin(), strikes.end(), spot->second);
                if (above == strikes.end()) center = static_cast<std::ptrdiff_t>(strikes.size() - 1);
                else {
                    center = static_cast<std::ptrdiff_t>(above - strikes.begin());
                    if (center > 0 && spot->second - strikes[static_cast<std::size_t>(center - 1)] <=
                                      strikes[static_cast<std::size_t>(center)] - spot->second)
                        --center;
                }
            }
            std::size_t count = 0;
            std::vector<brokers::OptionInstrument> expiryCandidates;
            expiryCandidates.reserve(std::min<std::size_t>(124, byStrike.size() * 2));
            for (std::size_t radius = 0; count < 124 && radius < strikes.size(); ++radius) {
                const std::ptrdiff_t indexes[] = {center - static_cast<std::ptrdiff_t>(radius),
                                                   center + static_cast<std::ptrdiff_t>(radius)};
                const std::size_t sides = radius == 0 ? 1 : 2;
                for (std::size_t side = 0; side < sides && count < 124; ++side) {
                    const auto index = indexes[side];
                    if (index < 0 || index >= static_cast<std::ptrdiff_t>(strikes.size())) continue;
                    for (auto& option : byStrike[strikes[static_cast<std::size_t>(index)]]) {
                        if (count >= 124) break;
                        expiryCandidates.push_back(std::move(option));
                        ++count;
                    }
                }
            }
            if (!expiryCandidates.empty()) candidates.push_back(std::move(expiryCandidates));
        }
    }
    // Round-robin the selected near-the-money contracts across underlyings and
    // expiries so one alphabetically early index cannot consume the broker cap.
    std::vector<brokers::OptionInstrument> selected;
    selected.reserve(std::min<std::size_t>(budget, groups.size() * 3 * 124));
    for (std::size_t depth = 0; selected.size() < budget; ++depth) {
        bool added = false;
        for (auto& group : candidates) {
            if (depth >= group.size()) continue;
            selected.push_back(std::move(group[depth]));
            added = true;
            if (selected.size() == budget) break;
        }
        if (!added) break;
    }
    return selected;
}

} // namespace

OptionChainConnector::~OptionChainConnector()
{
    stop();
}

void OptionChainConnector::start(vc::Chart& chart,
                                 brokers::BrokerManager::Connection& connection,
                                 const std::vector<vc::Instrument>& underlyings)
{
    m_chart = &chart;
    m_connection = &connection;
    chart.setOptionHistoryRequest([this](const vc::OptionContractKey& contract) {
        requestPremiumHistory(contract);
    });
    brokers::BrokerDataCallbacks callbacks;
    callbacks.optionQuote = [this](const vc::OptionQuoteUpdate& quote) {
        std::lock_guard lock(m_mutex);
        if (!m_stopping && m_chart) {
            const bool accepted = m_chart->updateOptionQuote(quote);
            ++m_optionQuoteUpdates;
            if (m_optionQuoteUpdates <= 5) {
                const auto storedExpiries = m_chart->optionExpiries(quote.contract.underlying);
                vc::log::info("Option quote stored: accepted=%s underlying=%s expiry=%lld strike=%.2f right=%s stored_expiries=%zu OI=%s gamma=%s IV=%s",
                    accepted ? "yes" : "no", quote.contract.underlying.c_str(),
                    static_cast<long long>(quote.contract.expiry), quote.contract.strikePrice,
                    quote.contract.right == vc::OptionRight::Call ? "call" : "put", storedExpiries.size(),
                    quote.openInterest ? "yes" : "no", quote.gamma ? "yes" : "no",
                    quote.impliedVolatility ? "yes" : "no");
            }
            const auto now = std::chrono::steady_clock::now();
            if (m_lastOptionQuoteLog.time_since_epoch().count() == 0 ||
                now - m_lastOptionQuoteLog >= std::chrono::minutes(1)) {
                vc::log::info("Options data received: updates=%llu latest=%s strike=%.2f expiry=%lld OI=%s gamma=%s IV=%s",
                    static_cast<unsigned long long>(m_optionQuoteUpdates), quote.contract.underlying.c_str(),
                    quote.contract.strikePrice, static_cast<long long>(quote.contract.expiry),
                    quote.openInterest ? "yes" : "no", quote.gamma ? "yes" : "no",
                    quote.impliedVolatility ? "yes" : "no");
                m_lastOptionQuoteLog = now;
            }
        }
    };
    callbacks.optionTrade = [this](const vc::OptionFlowTrade& update) {
        std::lock_guard lock(m_mutex);
        if (m_stopping || !m_chart) return;
        auto trade = update;
        trade.underlyingPrice = m_chart->optionSpot(trade.underlyingKey).value_or(0.0);
        m_chart->submitOptionFlowTrade(trade);
    };
    callbacks.optionGreeks = [this](const vc::OptionGreeks& greeks) {
        std::lock_guard lock(m_mutex);
        if (!m_stopping && m_chart) {
            m_chart->updateOptionGreeks(greeks);
        }
    };
    callbacks.timestampedMarketDepth = [this](std::span<const vc::MarketDepthLevel> levels,
                                               vc::TimestampNs timestamp) {
        std::lock_guard lock(m_mutex);
        if (!m_stopping && m_chart) {
            m_chart->updateMarketDepth(levels, timestamp);
        }
    };
    connection.setDataCallbacks(std::move(callbacks));
    chart.setOptionChainDemandChanged([this](bool needed, const vc::Instrument& active) {
        onOptionChainDemandChanged(needed, active);
    });
    (void)underlyings; // The broker catalog is requested only when an option-chain indicator is active.
}

void OptionChainConnector::requestOptionCatalog()
{
    std::vector<vc::Instrument> underlyings;
    {
        std::lock_guard lock(m_mutex);
        if (m_stopping || !m_demandEnabled || m_catalogRequested || !m_connection) return;
        m_catalogRequested = true;
        underlyings = m_chart ? m_chart->instruments().all() : std::vector<vc::Instrument>{};
    }
    vc::log::info("Options data request sent: instrument catalog for %zu underlyings", underlyings.size());
    m_adapter.requestOptionInstruments(underlyings,
        [this](std::vector<brokers::OptionInstrument> instruments) {
            onOptionInstruments(std::move(instruments));
        });
}

void OptionChainConnector::onOptionChainDemandChanged(bool needed, const vc::Instrument& activeInstrument)
{
    bool loadCatalog = false;
    {
        std::lock_guard lock(m_mutex);
        if (m_stopping) return;
        const std::string nextRoot = underlyingRoot(activeInstrument.symbol);
        const bool changed = needed != m_demandEnabled || (needed &&
            (nextRoot != m_activeRoot || activeInstrument.cacheKey() != m_demandInstrument.cacheKey()));
        if (!changed) return;
        if (m_demandEnabled) {
            for (const auto generation : m_spotGenerations) m_adapter.unsubscribe(generation);
            for (const auto generation : m_optionGenerations) m_adapter.unsubscribe(generation);
            m_spotGenerations.clear();
            m_optionGenerations.clear();
            m_spotPrices.clear();
            m_lastRecenterSpot.clear();
            m_spotSeen.clear();
        }
        m_demandEnabled = needed;
        m_activeRoot = nextRoot;
        m_demandInstrument = activeInstrument;
        if (!needed) {
            return;
        }
        loadCatalog = !m_catalogRequested;
        if (m_catalogRequested && !m_optionCatalog.empty()) {
            // The catalog is cached for this session; symbol changes only
            // activate that symbol's spot, quotes, and Greeks.
            std::map<std::string, vc::Instrument> candidates;
            for (const auto& contract : m_optionCatalog) {
                if (underlyingRoot(contract.underlying.symbol) != m_activeRoot) continue;
                const auto key = contract.underlying.cacheKey();
                if (!candidates.contains(key) || contract.underlying.exchange == "NSE")
                    candidates[key] = contract.underlying;
            }
            for (const auto& [key, item] : candidates) {
                const auto generation = vc::nextMarketDataGeneration();
                m_spotGenerations.push_back(generation);
                m_adapter.subscribeLive(item, generation,
                    [this, key](std::uint64_t, const vc::Tick& tick) { updateSpot(key, tick); });
                m_reservedSpotSlots = 1;
                break;
            }
            refreshOptionSubscriptions();
            requestGreeksForActive(activeInstrument);
        }
    }
    if (loadCatalog) requestOptionCatalog();
}

void OptionChainConnector::onOptionInstruments(
    std::vector<brokers::OptionInstrument> instruments)
{
    const std::size_t receivedInstrumentCount = instruments.size();
    bool activate = false;
    vc::Instrument active;
    {
        std::lock_guard lock(m_mutex);
        if (m_stopping) return;
        vc::log::info("Options data received: instrument catalog contracts=%zu", receivedInstrumentCount);
        const auto now = std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        std::map<std::pair<std::string, vc::TimestampNs>, std::vector<double>> strikesByExpiry;
        std::vector<vc::OptionContractKey> knownContracts;
        for (const auto& contract : instruments) {
            if (contract.expiry < now || contract.strike <= 0.0) continue;
            const auto underlyingKey = contract.underlying.cacheKey();
            knownContracts.push_back({underlyingKey, contract.expiry, contract.strike, contract.right});
            m_contractInstruments[{underlyingKey, contract.expiry,
                                   contract.strike, contract.right}] = contract.instrument;
            strikesByExpiry[{underlyingKey, contract.expiry}].push_back(contract.strike);
        }
        if (m_chart) m_chart->registerOptionContracts(knownContracts);
        for (auto& [key, strikes] : strikesByExpiry) {
            if (m_strikeSteps.contains(key.first)) continue;
            std::sort(strikes.begin(), strikes.end());
            strikes.erase(std::unique(strikes.begin(), strikes.end()), strikes.end());
            double step = 0.0;
            for (std::size_t i = 1; i < strikes.size(); ++i) {
                const double gap = strikes[i] - strikes[i - 1];
                if (gap > 0.0 && (step == 0.0 || gap < step)) step = gap;
            }
            if (step > 0.0) m_strikeSteps[key.first] = step;
        }
        m_optionCatalog = std::move(instruments);
        activate = m_demandEnabled;
        if (activate) m_activeRoot.clear(); // Force initial subscriptions once the lazy catalog arrives.
        active = m_demandInstrument;
    }
    if (activate) onOptionChainDemandChanged(true, active);
}

void OptionChainConnector::requestGreeksForActive(const vc::Instrument& activeInstrument)
{
    if (activeInstrument.symbol.empty()) return;
    const std::string root = underlyingRoot(activeInstrument.symbol);
    std::map<vc::TimestampNs, vc::Instrument> expiries;
    for (const auto& contract : m_optionCatalog) {
        if (contract.underlying.exchange != "NSE" ||
            underlyingRoot(contract.underlying.symbol) != root) continue;
        expiries.try_emplace(contract.expiry, contract.underlying);
    }
    std::size_t count = 0;
    for (const auto& [expiry, underlying] : expiries) {
        if (count++ >= 3) break;
        const std::string requestKey = underlying.cacheKey() + "@" + std::to_string(expiry);
        if (!m_requestedGreeks.insert(requestKey).second) continue;
        vc::log::info("Options Greeks request queued: chart_underlying=%s api_underlying=%s expiry=%lld priority=active-chart",
            activeInstrument.cacheKey().c_str(), underlyingRoot(underlying.symbol).c_str(),
            static_cast<long long>(expiry));
        m_adapter.requestOptionGreeks(underlying, expiry);
    }
}

void OptionChainConnector::updateSpot(const std::string& underlyingKey, const vc::Tick& tick)
{
    std::lock_guard lock(m_mutex);
    if (m_stopping || !m_demandEnabled || !m_chart || !std::isfinite(tick.price) || tick.price <= 0.0) return;
    m_chart->updateOptionSpot(underlyingKey, tick.timestamp, tick.price);
    m_spotPrices[underlyingKey] = tick.price;
    bool refresh = m_spotSeen.insert(underlyingKey).second;
    const auto lastCenter = m_lastRecenterSpot.find(underlyingKey);
    if (!refresh && lastCenter != m_lastRecenterSpot.end()) {
        const auto step = m_strikeSteps.find(underlyingKey);
        refresh = step != m_strikeSteps.end() &&
                  std::abs(tick.price - lastCenter->second) >= step->second;
    }
    if (refresh) refreshOptionSubscriptions();
}

// Called with m_mutex held. A first live spot update recenters all live option
// windows to the nearest listed strike (ATM), while preserving the broker cap.
void OptionChainConnector::refreshOptionSubscriptions()
{
    for (const auto generation : m_optionGenerations) m_adapter.unsubscribe(generation);
    m_optionGenerations.clear();
    if (!m_demandEnabled) return;
    const std::size_t available = m_adapter.availableLiveSubscriptionSlots();
    const std::size_t pendingSpotReserve = m_reservedSpotSlots > m_spotSeen.size()
        ? m_reservedSpotSlots - m_spotSeen.size() : 0;
    const std::size_t budget = available > pendingSpotReserve ? available - pendingSpotReserve : 0;
    std::vector<brokers::OptionInstrument> activeCatalog;
    for (const auto& contract : m_optionCatalog)
        if (underlyingRoot(contract.underlying.symbol) == m_activeRoot)
            activeCatalog.push_back(contract);
    const auto contracts = nearestContracts(std::move(activeCatalog), budget, m_spotPrices);
    m_lastRecenterSpot = m_spotPrices;
    for (const auto& contract : contracts) {
        const auto generation = vc::nextMarketDataGeneration();
        m_optionGenerations.push_back(generation);
        m_adapter.subscribeLive(contract.instrument, generation,
            [](std::uint64_t, const vc::Tick&) {});
    }
}

void OptionChainConnector::requestPremiumHistory(const vc::OptionContractKey& contract)
{
    vc::Instrument instrument;
    std::uint64_t generation = 0;
    {
        std::lock_guard lock(m_mutex);
        if (m_stopping || !m_chart || m_requestedHistory.contains(contract)) return;
        const auto found = m_contractInstruments.find(contract);
        if (found == m_contractInstruments.end()) return;
        instrument = found->second;
        m_requestedHistory.insert(contract);
        generation = vc::nextMarketDataGeneration();
        m_generations.push_back(generation);
    }
    vc::MarketHistoryRequest request;
    request.symbol = instrument.symbol;
    request.instrument = instrument;
    request.timeframe = vc::Timeframe::minutes(1);
    request.generation = generation;
    m_adapter.requestHistory(request, [this, contract](std::uint64_t, vc::MarketHistory history) {
        std::lock_guard lock(m_mutex);
        if (!m_stopping && m_chart && history.success)
            m_chart->setOptionPremiumHistory(contract, history.candles);
    });
}

void OptionChainConnector::stop() noexcept
{
    std::lock_guard lock(m_mutex);
    if (m_stopping) return;
    m_stopping = true;
    if (m_connection) m_connection->clearDataCallbacks();
    if (m_chart) {
        m_chart->setOptionHistoryRequest({});
        m_chart->setOptionChainDemandChanged({});
    }
    for (const auto generation : m_generations) m_adapter.unsubscribe(generation);
    for (const auto generation : m_spotGenerations) m_adapter.unsubscribe(generation);
    for (const auto generation : m_optionGenerations) m_adapter.unsubscribe(generation);
    m_generations.clear();
    m_spotGenerations.clear();
    m_optionGenerations.clear();
    m_optionCatalog.clear();
    m_spotPrices.clear();
    m_lastRecenterSpot.clear();
    m_strikeSteps.clear();
    m_spotSeen.clear();
    m_reservedSpotSlots = 0;
    m_contractInstruments.clear();
    m_requestedHistory.clear();
    m_requestedGreeks.clear();
    m_chart = nullptr;
}

} // namespace vc::terminal
