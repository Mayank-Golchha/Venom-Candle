// Zerodha Kite Connect v3 broker adapter for Venom Candle.
//
// Child of vc::brokers::BrokerAdapter. Translates Kite Connect v3 REST and
// binary Kite Ticker messages into source-neutral `vc` types. No `vc` type is
// redefined.
//
//   - History: GET /instruments/historical/:token/:interval (async, chunked,
//     paced). Other timeframes are re-bucketed from the nearest native interval.
//   - Live ticks/quotes/depth: the binary Kite Ticker feed in `full` mode. Five
//     real depth levels per side; no level is invented or padded.
//   - Options: the instrument master for contracts; REST /quote snapshots for
//     option prices and open interest. Kite Connect does not publish option
//     Greeks, so `supportsGreeks` is false.
//   - REST fallback: /quote for symbols beyond the live-stream budget.
//
// Authentication is host-configured (ZerodhaCredentials); nothing is
// hardcoded and secrets are never logged. Supply a daily access token, or a
// request_token plus api_secret to exchange it for an access token. Kite
// access tokens expire at 06:00 IST each day.
//
// Broker id: "zerodha". Display: "Zerodha". Logo: brokers/zerodha/logo.svg.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "brokers/BrokerAdapter.h"
#include "brokers/common/DepthBook.h"
#include "brokers/common/RateLimiter.h"

#include "ZerodhaProtocol.h"
#include "ZerodhaRest.h"
#include "ZerodhaWebSocket.h"

namespace vc::brokers {

// ---------------------------------------------------------------------------
// Configuration
// ---------------------------------------------------------------------------

struct ZerodhaCredentials {
    std::string apiKey;      // public Kite Connect API key
    std::string apiSecret;   // used only for request_token -> access_token
    std::string accessToken; // daily session token
    std::string requestToken; // one-time login token (optional)
    std::string userId;      // profile user id (optional metadata)
};

struct ZerodhaConfig {
    ZerodhaCredentials credentials;

    // Official production hosts (overridable for tests/proxies).
    std::string apiBaseUrl = "https://api.kite.trade";
    std::string wsUrl = "wss://ws.kite.trade";
    std::string loginUrl = "https://kite.zerodha.com/connect/login";

    std::string defaultExchange = "NSE";

    // Kite publishes 1 quote request per second and 3 historical requests per
    // second. Small margins keep the adapter below both limits.
    int historyRequestSpacingMs = 350;
    int restQuoteRequestSpacingMs = 1'100;
    int optionChainRequestSpacingMs = 1'100;

    long restTimeoutSeconds = 30;
    long masterTimeoutSeconds = 120;

    // Kite allows 3000 instruments per WebSocket connection and three
    // connections per API key. This adapter owns one connection.
    std::size_t maxInstrumentsPerConnection = zerodha::kMaxInstrumentsPerConnection;

    int webSocketConnectTimeoutSeconds = 15;
    int reconnectInitialMs = 1'000;
    int reconnectMaxMs = 30'000;
    bool webSocketTlsVerifyPeer = true;
    std::string webSocketTlsCaPath;

    std::size_t restWorkerCount = 1;

    // When true, connect() calls GET /user/profile to verify a supplied token.
    bool validateTokenOnConnect = false;

    // 0 -> one endpoint window for the resolution, using Kite's per-request
    // day caps. Longer explicit requests are still chunked automatically.
    int historyMaxDaysDefault = 0;
};

// ---------------------------------------------------------------------------
// Adapter
// ---------------------------------------------------------------------------

class ZerodhaAdapter final : public vc::brokers::BrokerAdapter {
public:
    explicit ZerodhaAdapter(ZerodhaConfig config = {});
    ~ZerodhaAdapter() override; // calls shutdown()

    ZerodhaAdapter(const ZerodhaAdapter&) = delete;
    ZerodhaAdapter& operator=(const ZerodhaAdapter&) = delete;

    // ---- BrokerAdapter metadata ------------------------------------------
    [[nodiscard]] std::string_view brokerId() const noexcept override { return "zerodha"; }
    [[nodiscard]] std::string_view displayName() const noexcept override { return "Zerodha"; }
    [[nodiscard]] std::string_view logoPath() const noexcept override {
        return "brokers/zerodha/logo.svg";
    }
    [[nodiscard]] BrokerCapabilities capabilities() const noexcept override {
        BrokerCapabilities caps;
        caps.maxBidDepth = zerodha::kMaxDepthLevels;
        caps.maxAskDepth = zerodha::kMaxDepthLevels;
        caps.supportsLiveTicks = true;
        caps.supportsMarketDepth = true;
        caps.supportsVariableDepth = true;
        caps.supportsHistoricalCandles = true;
        caps.supportsHistoricalTicks = false;
        caps.supportsOptionsChain = true;
        caps.supportsGreeks = false; // Kite Connect has no Greeks endpoint
        caps.supportsRestQuotes = true;
        caps.supportsInstrumentSearch = true;
        caps.supportsOptionFlowTrades = true;
        caps.supportsReconnect = true;
        caps.supportsBinaryProtocol = true;
        caps.supportsJsonProtocol = true;
        return caps;
    }
    [[nodiscard]] std::size_t maxLiveSubscriptions() const noexcept override {
        return m_config.maxInstrumentsPerConnection;
    }
    [[nodiscard]] std::size_t availableLiveSubscriptionSlots() const noexcept override;
    [[nodiscard]] int restLiveQuoteRequestsPerMinute() const noexcept override { return 60; }
    [[nodiscard]] std::size_t restLiveQuoteBatchSize() const noexcept override { return 500; }
    void requestRestLiveQuotes(std::vector<vc::Instrument> instruments,
                               RestLiveQuotesCallback callback) override;

    [[nodiscard]] vc::Instrument defaultChartInstrument() const override {
        vc::Instrument instrument;
        instrument.id = "738561"; // Kite instrument token for RELIANCE (NSE)
        instrument.name = "Reliance Industries";
        instrument.symbol = "RELIANCE";
        instrument.exchange = "NSE";
        instrument.supportsOptions = true;
        instrument.isIndex = false;
        instrument.contractMultiplier = 1.0;
        return instrument;
    }
    std::vector<vc::Instrument> chartInstruments() override;
    std::vector<vc::Instrument> searchInstruments() override { (void)chartInstruments(); return instruments(); }

    // ---- MarketDataSource -------------------------------------------------
    void requestHistory(const vc::MarketHistoryRequest& request,
                        HistoryCallback callback) override;
    void subscribeLive(const std::string& symbol, std::uint64_t generation,
                       LiveCallback callback) override;
    void subscribeLive(const vc::Instrument& instrument, std::uint64_t generation,
                       LiveCallback callback) override;
    void unsubscribe(std::uint64_t generation) noexcept override;

    // ---- Authentication (host-driven; no hardcoded secrets) ---------------
    void setCredentials(ZerodhaCredentials credentials);
    [[nodiscard]] ZerodhaCredentials credentials() const;
    // Uses an existing access token, or exchanges request_token + api_secret.
    // The WebSocket is opened lazily by the first subscription.
    bool connect();
    // Re-runs the request_token -> access_token exchange when a fresh
    // request_token is configured. Kite has no refresh-token endpoint.
    bool exchangeRequestToken();
    [[nodiscard]] std::string loginUrl() const;
    void disconnect() noexcept override;
    void shutdown() noexcept override;
    [[nodiscard]] bool isShutdown() const noexcept { return m_shutdown.load(); }
    [[nodiscard]] const ZerodhaConfig& config() const noexcept { return m_config; }

    // ---- credentials.json (broker-specific) ------------------------------
    static constexpr const char* kDefaultCredentialsPath =
        "brokers/zerodha/credentials.json";
    bool loadCredentials(const std::string& path = kDefaultCredentialsPath);
    bool loadCredentialsFromJson(std::string_view json);
    bool connectWithCredentials(std::string_view json, std::string& error) override;
    [[nodiscard]] std::string lastCredentialError() const;

    // ---- Instrument catalog ----------------------------------------------
    // Downloads/caches the exchange-wise instrument masters. Returns the number
    // of records parsed.
    std::size_t refreshInstrumentCatalog();
    [[nodiscard]] std::vector<vc::Instrument> instruments() const;
    void requestOptionInstruments(const std::vector<vc::Instrument>& underlyings,
                                  OptionInstrumentsCallback callback) override;
    void requestOptionGreeks(const vc::Instrument& underlying,
                             vc::TimestampNs expiry) override;
    [[nodiscard]] std::optional<vc::Instrument> lookupInstrument(
        const std::string& exchange, const std::string& symbol);

private:
    struct OptionMeta {
        std::string underlyingKey;
        std::string underlyingCode;
        std::int64_t expiryNs = 0;
        double strike = 0.0;
        vc::OptionRight right = vc::OptionRight::Call;
        double multiplier = 1.0;
    };

    struct Subscription {
        std::uint64_t generation = 0;
        vc::Instrument instrument;
        std::string token;
        std::string tokenKey;
        std::atomic<bool> active{true};
        LiveCallback callback;
        std::shared_ptr<const OptionMeta> option;
        // Single transport thread writes these.
        bool hasLastQuote = false;
        double lastPrice = 0.0;
        double lastVolume = 0.0;
        double lastQuantity = 0.0;
        std::int64_t lastTimestampNs = 0;
        double previousClose = 0.0;
    };

    struct ResolvedInstrument {
        std::string token;
        std::string exchange; // canonical Kite exchange
        std::string symbol;
        std::string instrumentType;
        bool isIndex = false;
    };

    struct HistoryJob {
        vc::MarketHistoryRequest request;
        HistoryCallback callback;
    };

    struct HistoryFinish {
        ZerodhaAdapter& owner;
        std::uint64_t generation;
        ~HistoryFinish() { owner.finishHistory(generation); }
    };

    // ---- internals --------------------------------------------------------
    void startWorkers();
    void historyWorker();
    void restWorker();
    bool cancelled(std::uint64_t generation) const;
    void finishHistory(std::uint64_t generation) noexcept;

    void subscribeInternal(const vc::Instrument& instrument, std::uint64_t generation,
                           LiveCallback callback);
    void subscribeResolved(const vc::Instrument& instrument,
                           const ResolvedInstrument& resolved,
                           std::uint64_t generation, LiveCallback callback);
    void removeLiveSubscription(std::uint64_t generation) noexcept;
    void promotePrimaryLocked();

    void ensureWebSocket();
    void stopWebSocket();
    void sendTokenSubscription(std::uint32_t token, bool subscribe);
    std::vector<std::string> buildSubscribePayloads() const;
    void onWsBinary(std::span<const std::byte> data);
    void onWsText(std::string_view text);
    static bool packetVisitor(void* context, const zerodha::TickPacket& packet);
    void handlePacket(const zerodha::TickPacket& packet);
    void emitTick(const std::shared_ptr<Subscription>& subscription,
                  const vc::Tick& tick);
    void publishDepth(std::span<const vc::MarketDepthLevel> levels, vc::TimestampNs timestamp = 0);

    void runHistory(HistoryJob job);
    bool fetchCandlesChunked(const ResolvedInstrument& resolved,
                             const zerodha::Resolution& resolution,
                             std::int64_t fromNs, std::int64_t toNs,
                             std::uint64_t generation,
                             std::vector<vc::Candle>& out);
    bool throttleHistory(std::uint64_t generation);

    std::size_t downloadInstrumentCatalog();
    void rebuildCatalogIndexes();
    std::shared_ptr<const OptionMeta> optionMetaFor(
        const ResolvedInstrument& resolved) const;
    [[nodiscard]] std::string underlyingCodeFor(const vc::Instrument& instrument) const;
    [[nodiscard]] vc::Instrument underlyingInstrumentFor(
        const std::string& code) const;

    [[nodiscard]] std::string defaultExchange() const noexcept;
    [[nodiscard]] bool catalogEmpty() const;
    [[nodiscard]] std::optional<ResolvedInstrument> resolveInstrument(
        const vc::Instrument& instrument) const;

    void runRestTask(std::function<void()> task);
    [[nodiscard]] bool hasActiveSubscriptions() const;

    // members
    ZerodhaConfig m_config;

    std::atomic<bool> m_shutdown{false};
    std::atomic<bool> m_acceptingCallbacks{true};

    mutable std::mutex m_mutex;
    std::unordered_map<std::uint64_t, std::shared_ptr<Subscription>> m_subscriptions;
    std::unordered_set<std::uint64_t> m_cancelledGenerations;
    std::unordered_map<std::uint64_t, std::size_t> m_pendingHistory;
    std::unordered_map<std::string, std::unordered_set<std::uint64_t>> m_tokenToGenerations;
    std::unordered_map<std::string, std::shared_ptr<common::DepthBook>> m_depthBooks;
    std::unordered_map<std::string, std::shared_ptr<const OptionMeta>> m_optionMetaByToken;
    std::unordered_map<std::string, vc::Instrument> m_underlyingByCode;
    std::unordered_map<std::string, ResolvedInstrument> m_resolvedBySymbol;
    std::unordered_map<std::string, vc::Instrument> m_instrumentByToken;
    std::unordered_map<std::string, std::string> m_instrumentTypeByToken;
    std::vector<zerodha::InstrumentRecord> m_catalog;
    std::size_t m_catalogRecords = 0;
    std::atomic<std::uint64_t> m_primaryGeneration{0};
    std::mutex m_catalogLoadMutex;
    std::condition_variable m_catalogLoadCv;
    bool m_catalogLoading = false;
    bool m_catalogAttempted = false;

    // credentials (local file; secrets are never logged and are wiped)
    mutable std::mutex m_credMutex;
    std::string m_lastCredentialError;

    // history worker
    std::thread m_historyThread;
    std::mutex m_historyMutex;
    std::condition_variable m_historyCv;
    std::deque<HistoryJob> m_historyQueue;
    bool m_historyStop = false;

    common::RateLimiter m_historyLimiter;
    common::RateLimiter m_restQuoteLimiter;
    common::RateLimiter m_optionChainLimiter;

    // async REST worker
    std::vector<std::thread> m_restThreads;
    std::mutex m_restMutex;
    std::condition_variable m_restCv;
    std::deque<std::function<void()>> m_restQueue;
    std::atomic<bool> m_restStop{false};

    // websocket
    zerodha::ZerodhaWebSocket m_ws;
    zerodha::ZerodhaRest m_rest;
    std::mutex m_wsMutex;
    std::atomic<bool> m_wsStarted{false};

    // transport scratch (single socket callback thread)
    std::string m_tokenScratch;
    std::vector<std::shared_ptr<Subscription>> m_matchingSubscriptions;
    std::shared_ptr<common::DepthBook> m_matchingDepthBook;
};

} // namespace vc::brokers
