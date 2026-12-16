#include "ExampleAdapter.h"

#include <algorithm>
#include <utility>

#include "brokers/common/JsonHelpers.h"
#include "nlohmann/json.hpp"

namespace vc::brokers::example {

ExampleAdapter::ExampleAdapter() : ExampleAdapter(ExampleConfig{}) {}

ExampleAdapter::ExampleAdapter(ExampleConfig config)
    : m_config(std::move(config)) {
    m_depthBook.reserve(5, 5); // TODO: use the provider's maximum depth.
}

ExampleAdapter::~ExampleAdapter() { shutdown(); }

BrokerCapabilities ExampleAdapter::capabilities() const noexcept {
    BrokerCapabilities caps;
    // Declare only what the provider actually offers. A variable-depth feed can
    // publish fewer than the maximum; consumers must not assume a fixed size.
    caps.maxBidDepth = 5;
    caps.maxAskDepth = 5;
    caps.supportsLiveTicks = true;
    caps.supportsMarketDepth = true;
    caps.supportsVariableDepth = true;
    caps.supportsHistoricalCandles = true;
    caps.supportsHistoricalTicks = false;
    caps.supportsOptionsChain = false;
    caps.supportsGreeks = false;
    caps.supportsRestQuotes = false;
    caps.supportsInstrumentSearch = false;
    caps.supportsOrderUpdates = false;
    caps.supportsOptionFlowTrades = false;
    caps.supportsReconnect = true;
    caps.supportsBinaryProtocol = false;
    caps.supportsJsonProtocol = true;
    return caps;
}

std::size_t ExampleAdapter::availableLiveSubscriptionSlots() const noexcept {
    std::lock_guard lock(m_mutex);
    const std::size_t cap = maxLiveSubscriptions();
    return m_subscriptions.size() >= cap ? 0 : cap - m_subscriptions.size();
}

bool ExampleAdapter::connectWithCredentials(std::string_view credentialsJson,
                                            std::string& error) {
    error.clear();
    try {
        const auto document = nlohmann::json::parse(credentialsJson);
        if (!document.is_object()) {
            error = "credentials must be a JSON object";
            return false;
        }
        // TODO: replace with the provider's documented field names.
        const std::string apiKey = common::text(document, "api_key");
        const std::string clientCode = common::text(document, "client_code");
        const std::string accessToken = common::text(document, "access_token");
        if (apiKey.empty() || clientCode.empty() || accessToken.empty()) {
            error = "api_key, client_code and access_token are required";
            return false;
        }
        std::lock_guard lock(m_mutex);
        m_config.apiKey = apiKey;
        m_config.clientCode = clientCode;
        m_config.accessToken = accessToken;
        m_config.restBaseUrl = common::text(document, "rest_base_url", m_config.restBaseUrl);
        m_config.webSocketUrl = common::text(document, "websocket_url", m_config.webSocketUrl);
        m_shutdown.store(false);
        return true;
    } catch (const std::exception& ex) {
        error = std::string("invalid credentials JSON: ") + ex.what();
        return false;
    }
}

void ExampleAdapter::disconnect() noexcept {
    std::vector<std::thread> workers;
    {
        std::lock_guard lock(m_mutex);
        m_subscriptions.clear();
        workers.swap(m_historyWorkers);
    }
    for (auto& worker : workers) {
        if (worker.joinable()) worker.join();
    }
}

void ExampleAdapter::shutdown() noexcept {
    m_shutdown.store(true);
    disconnect();
    m_shutdown.store(true);
}

void ExampleAdapter::requestHistory(const MarketHistoryRequest& request,
                                    HistoryCallback callback) {
    if (m_shutdown.load()) return;
    std::lock_guard lock(m_mutex);
    if (m_shutdown.load()) return;
    // TODO: call the provider's history endpoint (ideally through
    // common::RestClient) and convert rows into vc::Candle. This worker keeps
    // the request asynchronous and preserves the caller's generation.
    m_historyWorkers.emplace_back([this, request, callback = std::move(callback)] {
        vc::MarketHistory history;
        history.success = false;
        if (!m_shutdown.load() && callback) callback(request.generation, std::move(history));
    });
}

void ExampleAdapter::subscribeLive(const std::string& symbol,
                                   std::uint64_t generation,
                                   LiveCallback callback) {
    Instrument instrument;
    instrument.symbol = symbol;
    addSubscription(instrument, generation, std::move(callback));
}

void ExampleAdapter::subscribeLive(const Instrument& instrument,
                                   std::uint64_t generation,
                                   LiveCallback callback) {
    addSubscription(instrument, generation, std::move(callback));
}

void ExampleAdapter::addSubscription(const Instrument& instrument,
                                     std::uint64_t generation,
                                     LiveCallback callback) {
    if (m_shutdown.load()) return;
    auto subscription = std::make_shared<Subscription>();
    subscription->instrument = instrument;
    subscription->generation = generation;
    subscription->callback = std::move(callback);
    std::lock_guard lock(m_mutex);
    if (m_shutdown.load()) return;
    // TODO: send the provider subscription message (and update the reconnect
    // payload with the currently active set). Keep the callback generation
    // unchanged when a tick arrives.
    m_subscriptions[generation] = std::move(subscription);
}

void ExampleAdapter::unsubscribe(std::uint64_t generation) noexcept {
    std::lock_guard lock(m_mutex);
    const auto it = m_subscriptions.find(generation);
    if (it == m_subscriptions.end()) return;
    // TODO: send the provider unsubscribe message when no other generation
    // still uses the underlying token.
    m_subscriptions.erase(it);
}

} // namespace vc::brokers::example
