#pragma once

#include <functional>
#include <limits>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "brokers/BrokerCapabilities.h"
#include "data/MarketDepth.h"
#include "data/MarketDataSource.h"
#include "data/OptionChain.h"
#include "data/OptionGreeks.h"
#include "data/OptionFlowAnalytics.h"

namespace vc::brokers {

// Broker-neutral option contract returned by an adapter's asynchronous
// catalog request. `underlying` uses Instrument::cacheKey() in the chart.
struct OptionInstrument {
    Instrument instrument;
    Instrument underlying;
    TimestampNs expiry = 0;
    double strike = 0.0;
    OptionRight right = OptionRight::Call;
    double contractMultiplier = 1.0;
};

struct RestLiveQuote {
    Instrument instrument;
    Tick tick;
};

// Optional push paths for broker data not carried by MarketDataSource's
// candle/trade callbacks. A host wires these callbacks to the matching Chart
// update methods. The depth span is valid only until the callback returns.
struct BrokerDataCallbacks {
    std::function<void(const OptionQuoteUpdate&)> optionQuote;
    // Normalized option execution event. Adapters convert provider quantity,
    // lot size, contract identity, timestamp and best quote before publishing.
    std::function<void(const OptionFlowTrade&)> optionTrade;
    std::function<void(const OptionGreeks&)> optionGreeks;
    std::function<void(double strike, TimestampNs timestamp, double ltp)> strikeLtp;
    std::function<void(double strike, TimestampNs timestamp, double ltp,
                       const std::optional<double>& delta,
                       const std::optional<double>& gamma,
                       const std::optional<double>& theta,
                       const std::optional<double>& vega,
                       const std::optional<double>& rho)> strikeData;
    std::function<void(std::span<const MarketDepthLevel>)> marketDepth;
    std::function<void(std::span<const MarketDepthLevel>, vc::TimestampNs)> timestampedMarketDepth;
};

// Parent contract for every broker integration. A broker implementation must
// provide the metadata and all three market-data operations below. Convert
// provider-specific messages to vc types inside the child class so chart code
// sees the same API for every broker.
class BrokerAdapter : public MarketDataSource {
public:
    using OptionInstrumentsCallback = std::function<void(std::vector<OptionInstrument>)>;
    using RestLiveQuotesCallback = std::function<void(std::vector<RestLiveQuote>)>;

    ~BrokerAdapter() override = default;

    // Stable key used by BrokerManager::add()/connection().
    [[nodiscard]] virtual std::string_view brokerId() const noexcept = 0;
    [[nodiscard]] virtual std::string_view displayName() const noexcept = 0;
    // Relative path from the application asset root, e.g. brokers/acme/logo.svg.
    [[nodiscard]] virtual std::string_view logoPath() const noexcept = 0;

    // Dynamic capability declaration. Hosts, chart tools and analytics query
    // this instead of assuming every broker supplies the same data. Defaults
    // describe an adapter that has not declared anything yet.
    [[nodiscard]] virtual BrokerCapabilities capabilities() const noexcept {
        return BrokerCapabilities{};
    }

    [[nodiscard]] virtual Instrument defaultChartInstrument() const { return {}; }
    // Broker-resolved cash/index instruments available to the chart search.
    // Adapters should return provider symbols and stable IDs from their
    // instrument master, rather than requiring the chart to guess tokens.
    virtual std::vector<Instrument> chartInstruments() { return {}; }
    virtual std::vector<Instrument> searchInstruments() { return chartInstruments(); }

    // Maximum number of distinct instruments that may be live at once on the
    // broker connection. Hosts should budget optional feeds (such as option
    // chains) against the remaining capacity. A broker with no published cap
    // may retain the default.
    [[nodiscard]] virtual std::size_t maxLiveSubscriptions() const noexcept {
        return std::numeric_limits<std::size_t>::max();
    }
    [[nodiscard]] virtual std::size_t availableLiveSubscriptionSlots() const noexcept {
        return maxLiveSubscriptions();
    }

    // Optional REST quote fallback for symbols beyond the live-stream budget.
    // Request pacing and batching are supplied by each broker adapter, while
    // the dashboard schedules these requests uniformly for every broker.
    [[nodiscard]] virtual int restLiveQuoteRequestsPerMinute() const noexcept { return 0; }
    [[nodiscard]] virtual std::size_t restLiveQuoteBatchSize() const noexcept { return 1; }
    virtual void requestRestLiveQuotes(std::vector<Instrument>,
                                       RestLiveQuotesCallback callback) {
        if (callback) callback({});
    }

    // Authentication remains implemented by each broker adapter, while the
    // host uses one broker-neutral login entry point.
    virtual bool connectWithCredentials(std::string_view, std::string& error) {
        error = "This broker adapter does not provide a login implementation.";
        return false;
    }
    virtual void disconnect() noexcept {}
    virtual void shutdown() noexcept {}
    // Optional console diagnostic for currently active streaming symbols.
    virtual void logLiveSubscriptionState(std::string_view) const {}

    // Adapters with instrument masters fetch/cache contracts on their worker
    // threads so this request never blocks chart startup. Implementations must
    // invoke the callback once, asynchronously, with an empty list on failure.
    // Quotes for these contracts must use underlying.cacheKey() in the update.
    virtual void requestOptionInstruments(const std::vector<Instrument>&,
                                          OptionInstrumentsCallback callback) {
        if (callback) callback({});
    }
    virtual void requestOptionGreeks(const Instrument&, TimestampNs) {}

    // Required by every child adapter. History callbacks must be asynchronous;
    // callbacks must receive the request/subscription generation unchanged.
    void requestHistory(const MarketHistoryRequest& request,
                       HistoryCallback callback) override = 0;
    void subscribeLive(const std::string& symbol, std::uint64_t generation,
                       LiveCallback callback) override = 0;
    void unsubscribe(std::uint64_t generation) noexcept override = 0;

    // Override this overload when the provider needs Instrument::id or exchange
    // metadata to create its live subscription. The base API falls back to symbol.
    void subscribeLive(const Instrument& instrument, std::uint64_t generation,
                       LiveCallback callback) override {
        MarketDataSource::subscribeLive(instrument, generation, std::move(callback));
    }

    // Optional quote/depth output. Replacing callbacks is configuration work;
    // publish calls are intended for broker callback threads. Tick streaming
    // remains on MarketDataSource's generation-scoped callback for efficiency.
    void setDataCallbacks(BrokerDataCallbacks callbacks) {
        std::lock_guard lock(m_callbackMutex);
        m_dataCallbacks = std::move(callbacks);
    }

protected:
    void publishOptionTrade(const OptionFlowTrade& update) const {
        auto callback = callbackCopy(&BrokerDataCallbacks::optionTrade);
        if (callback) callback(update);
    }
    void publishOptionQuote(const OptionQuoteUpdate& update) const {
        auto callback = callbackCopy(&BrokerDataCallbacks::optionQuote);
        if (callback) callback(update);
    }
    void publishOptionGreeks(const OptionGreeks& update) const {
        auto callback = callbackCopy(&BrokerDataCallbacks::optionGreeks);
        if (callback) callback(update);
    }
    void publishStrikeLtp(double strike, TimestampNs timestamp, double ltp) const {
        auto callback = callbackCopy(&BrokerDataCallbacks::strikeLtp);
        if (callback) callback(strike, timestamp, ltp);
    }
    void publishStrikeData(double strike, TimestampNs timestamp, double ltp,
                           const std::optional<double>& delta = {},
                           const std::optional<double>& gamma = {},
                           const std::optional<double>& theta = {},
                           const std::optional<double>& vega = {},
                           const std::optional<double>& rho = {}) const {
        auto callback = callbackCopy(&BrokerDataCallbacks::strikeData);
        if (callback) callback(strike, timestamp, ltp, delta, gamma, theta, vega, rho);
    }
    void publishMarketDepth(std::span<const MarketDepthLevel> levels, vc::TimestampNs timestamp = 0) const {
        auto callback = callbackCopy(&BrokerDataCallbacks::marketDepth);
        auto timed = callbackCopy(&BrokerDataCallbacks::timestampedMarketDepth);
        if (timed) timed(levels, timestamp);
        else if (callback) callback(levels);
    }

private:
    template <typename Callback>
    Callback callbackCopy(Callback BrokerDataCallbacks::*member) const {
        std::lock_guard lock(m_callbackMutex);
        return m_dataCallbacks.*member;
    }

    mutable std::mutex m_callbackMutex;
    BrokerDataCallbacks m_dataCallbacks;
};

} // namespace vc::brokers
