// Starter broker adapter.
//
// This file is intentionally provider-neutral. When you copy this directory to
// brokers/<broker-id>/, replace every TODO with that provider's endpoint,
// authentication, message formats and instrument rules. Do not add vendor
// parsing to brokers/common/: decoding belongs to the broker adapter.
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

#include "brokers/BrokerAdapter.h"
#include "brokers/common/DepthBook.h"

namespace vc::brokers::example {

struct ExampleConfig {
    // TODO: real provider endpoints.
    std::string restBaseUrl = "https://api.example.invalid";
    std::string webSocketUrl = "wss://stream.example.invalid";
    std::string apiKey;
    std::string clientCode;
    std::string accessToken;
    bool verifyTls = true;
    int reconnectInitialMs = 1000;
    int reconnectMaxMs = 30000;
};

class ExampleAdapter final : public BrokerAdapter {
public:
    ExampleAdapter();
    explicit ExampleAdapter(ExampleConfig config);
    ~ExampleAdapter() override;

    // ---- metadata + capabilities -----------------------------------------
    [[nodiscard]] std::string_view brokerId() const noexcept override { return "example"; }
    [[nodiscard]] std::string_view displayName() const noexcept override { return "Example Broker"; }
    [[nodiscard]] std::string_view logoPath() const noexcept override { return "brokers/example/logo.svg"; }
    [[nodiscard]] BrokerCapabilities capabilities() const noexcept override;

    [[nodiscard]] std::size_t maxLiveSubscriptions() const noexcept override { return 1000; }
    [[nodiscard]] std::size_t availableLiveSubscriptionSlots() const noexcept override;

    // ---- authentication ---------------------------------------------------
    // The host calls this with the raw contents of this broker's
    // credentials.json. Parse it here, validate required fields, and return a
    // user-readable error without logging secrets.
    bool connectWithCredentials(std::string_view credentialsJson,
                                std::string& error) override;
    void disconnect() noexcept override;
    void shutdown() noexcept override;

    // ---- market data ------------------------------------------------------
    void requestHistory(const MarketHistoryRequest& request,
                        HistoryCallback callback) override;
    void subscribeLive(const std::string& symbol, std::uint64_t generation,
                       LiveCallback callback) override;
    void subscribeLive(const Instrument& instrument, std::uint64_t generation,
                       LiveCallback callback) override;
    void unsubscribe(std::uint64_t generation) noexcept override;

private:
    struct Subscription {
        Instrument instrument;
        std::uint64_t generation = 0;
        LiveCallback callback;
    };

    void addSubscription(const Instrument& instrument, std::uint64_t generation,
                         LiveCallback callback);

    ExampleConfig m_config;
    mutable std::mutex m_mutex;
    std::unordered_map<std::uint64_t, std::shared_ptr<Subscription>> m_subscriptions;
    std::vector<std::thread> m_historyWorkers;
    std::atomic<bool> m_shutdown{false};

    // Reusable depth normalizer: preserves real levels and order counts and
    // never pads to a fixed size. Replace with the broker's own snapshot or
    // partial-update sink in the protocol decoder.
    common::DepthBook m_depthBook;
};

} // namespace vc::brokers::example
