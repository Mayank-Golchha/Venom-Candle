// DhanHQ v2 broker adapter for Venom Candle.
//
// Child of vc::brokers::BrokerAdapter. Translates Dhan v2 REST and binary
// market-feed messages into source-neutral `vc` types. No `vc` type is
// redefined.
//
//   - History: POST /charts/intraday and /charts/historical (async, chunked,
//     paced). Other timeframes are re-bucketed from the nearest native interval.
//   - Live ticks/quotes: the binary WebSocket feed (Ticker, Quote, Full, OI,
//     Prev Close packets).
//   - Depth: the dedicated 20/200-level WebSocket feed, selected explicitly or
//     auto-detected by falling back from 200 when Dhan reports no entitlement.
//   - Options: the public segment-wise instrument master for contracts,
//     /optionchain/expirylist and /optionchain for quotes and Greeks.
//   - REST fallback: /marketfeed/quote for symbols beyond the live budget.
//
// Authentication is host-configured (DhanCredentials); nothing is hardcoded and
// secrets are never logged. An access token can be supplied directly, generated
// from PIN + TOTP, or renewed with /RenewToken.
//
// Broker id: "dhan". Display: "Dhan". Logo: brokers/dhan/logo.svg.
#pragma once

#include <atomic>
#include <algorithm>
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

#include "DhanProtocol.h"
#include "DhanRest.h"
#include "DhanWebSocket.h"

namespace vc::brokers {

// ---------------------------------------------------------------------------
// Configuration
// ---------------------------------------------------------------------------

struct DhanCredentials {
    std::string clientId;    // Dhan client id, e.g. "1000000001"
    std::string accessToken; // daily JWT from Dhan Web or /generateAccessToken
    std::string pin;         // optional: used with totpSecret to mint a token
    std::string totpSecret;  // optional: Base32 TOTP secret
};

enum class DhanDepthMode : std::uint8_t { Auto, Twenty, TwoHundred };

struct DhanConfig {
    DhanCredentials credentials;

    // Official production hosts (overridable for tests/proxies).
    std::string apiBaseUrl = "https://api.dhan.co/v2";
    std::string authBaseUrl = "https://auth.dhan.co";
    std::string instrumentBaseUrl = "https://api.dhan.co/v2/instrument";
    std::string feedUrl = "wss://api-feed.dhan.co";
    std::string twentyDepthUrl = "wss://depth-api-feed.dhan.co/twentydepth";
    std::string twoHundredDepthUrl = "wss://full-depth-api.dhan.co/";
    DhanDepthMode depthMode = DhanDepthMode::Auto;

    std::string defaultExchange = "NSE_EQ";

    // Dhan publishes one quote request per second and one option-chain request
    // per three seconds per underlying/expiry. A small margin avoids 429s.
    int historyRequestSpacingMs = 1100;
    int restQuoteRequestSpacingMs = 1100;
    int optionChainRequestSpacingMs = 3100;
    int optionExpiryRequestSpacingMs = 3100;

    long restTimeoutSeconds = 30;
    long masterTimeoutSeconds = 120;

    // Standard Dhan feed permits 5000 instruments per connection. The
    // dedicated depth feed is more restrictive (50 at 20 levels; 1 at 200).
        std::size_t maxInstrumentsPerConnection = 5'000;
    std::size_t maxConnections = 5;

    int webSocketConnectTimeoutSeconds = 15;
    int reconnectInitialMs = 1'000;
    int reconnectMaxMs = 30'000;
    bool webSocketTlsVerifyPeer = true;
    std::string webSocketTlsCaPath;

    std::size_t restWorkerCount = 1;

    // When true, connect() calls GET /profile to verify a supplied token.
    // Off by default so an offline host can still configure the adapter.
    bool validateTokenOnConnect = false;

    // 0 -> one endpoint window for the resolution (89 days intraday, ten years
    // daily). Longer explicit requests are still chunked automatically.
    int historyMaxDaysDefault = 0;
};

// ---------------------------------------------------------------------------
// Adapter
// ---------------------------------------------------------------------------

class DhanAdapter final : public vc::brokers::BrokerAdapter {
public:
    explicit DhanAdapter(DhanConfig config = {});
    ~DhanAdapter() override; // calls shutdown()

    DhanAdapter(const DhanAdapter&) = delete;
    DhanAdapter& operator=(const DhanAdapter&) = delete;

    // ---- BrokerAdapter metadata ------------------------------------------
    [[nodiscard]] std::string_view brokerId() const noexcept override { return "dhan"; }
    [[nodiscard]] std::string_view displayName() const noexcept override { return "Dhan"; }
    [[nodiscard]] std::string_view logoPath() const noexcept override {
        return "brokers/dhan/logo.svg";
    }
    [[nodiscard]] BrokerCapabilities capabilities() const noexcept override {
        BrokerCapabilities caps;
        const auto levels = m_activeDepthLevels.load();
        caps.maxBidDepth = levels;
        caps.maxAskDepth = levels;
        caps.supportsLiveTicks = true;
        caps.supportsMarketDepth = true;
        caps.supportsVariableDepth = true;
        caps.supportsHistoricalCandles = true;
        caps.supportsHistoricalTicks = false;
        caps.supportsOptionsChain = true;
        caps.supportsGreeks = true;
        caps.supportsRestQuotes = true;
        caps.supportsInstrumentSearch = true;
        caps.supportsOptionFlowTrades = true;
        caps.supportsReconnect = true;
        caps.supportsBinaryProtocol = true;
        caps.supportsJsonProtocol = true;
        return caps;
    }
    [[nodiscard]] std::size_t maxLiveSubscriptions() const noexcept override {
        const std::size_t depthCap = m_activeDepthLevels.load() >= 200 ? 1 : 50;
        return std::min(m_config.maxInstrumentsPerConnection, depthCap);
    }
    [[nodiscard]] std::size_t availableLiveSubscriptionSlots() const noexcept override;
    [[nodiscard]] int restLiveQuoteRequestsPerMinute() const noexcept override { return 60; }
    [[nodiscard]] std::size_t restLiveQuoteBatchSize() const noexcept override { return 1'000; }
    void requestRestLiveQuotes(std::vector<vc::Instrument> instruments,
                               RestLiveQuotesCallback callback) override;

    [[nodiscard]] vc::Instrument defaultChartInstrument() const override {
        return {"2885", "Reliance Industries", "RELIANCE", "NSE_EQ", false, false, 1.0};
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
    void setCredentials(DhanCredentials credentials);
    [[nodiscard]] DhanCredentials credentials() const;
    // Uses an existing access token, or mints one from PIN + TOTP. The
    // WebSocket is opened lazily by the first subscription.
    bool connect();
    // GET /RenewToken for an active token.
    bool refreshAccessToken();
    void disconnect() noexcept override;
    void shutdown() noexcept override;
    [[nodiscard]] bool isShutdown() const noexcept { return m_shutdown.load(); }
    [[nodiscard]] const DhanConfig& config() const noexcept { return m_config; }

    // ---- credentials.json (broker-specific) ------------------------------
    static constexpr const char* kDefaultCredentialsPath = "brokers/dhan/credentials.json";
    bool loadCredentials(const std::string& path = kDefaultCredentialsPath);
    bool loadCredentialsFromJson(std::string_view json);
    bool connectWithCredentials(std::string_view json, std::string& error) override;
    [[nodiscard]] std::string lastCredentialError() const;

    // ---- Instrument catalog ----------------------------------------------
    // Downloads/caches the segment-wise instrument masters. Returns the number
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
        dhan::Segment segment = dhan::Segment::NseEq;
        std::string securityId;
        std::string wireKey;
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
        dhan::Segment segment = dhan::Segment::NseEq;
        std::string securityId;
        std::string instrumentType;
    };

    struct HistoryJob {
        vc::MarketHistoryRequest request;
        HistoryCallback callback;
    };

    struct HistoryFinish {
        DhanAdapter& owner;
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
    void ensureDepthWebSocket();
    void stopDepthWebSocket();
    void sendSubscription(dhan::Segment segment, const std::string& securityId,
                          bool subscribe);
    std::vector<std::string> buildSubscribePayloads() const;
    std::vector<std::string> buildFullDepthSubscribePayloads() const;
    void onWsBinary(std::span<const std::byte> data);
    void onWsText(std::string_view text);
    void onDepthWsBinary(std::span<const std::byte> data);
    void handleFullDepthUpdate(const dhan::FullDepthUpdate& update);
    static bool packetVisitor(void* context, const dhan::FeedPacket& packet);
    void handlePacket(const dhan::FeedPacket& packet);
    void emitTick(const std::shared_ptr<Subscription>& subscription,
                  const vc::Tick& tick);
    void publishDepth(std::span<const vc::MarketDepthLevel> levels);

    void runHistory(HistoryJob job);
    bool fetchCandlesChunked(const ResolvedInstrument& resolved,
                             const dhan::Resolution& resolution,
                             std::int64_t fromNs, std::int64_t toNs,
                             std::uint64_t generation,
                             std::vector<vc::Candle>& out);
    bool throttleHistory(std::uint64_t generation);

    std::size_t downloadInstrumentCatalog();
    void rebuildCatalogIndexes();
    std::shared_ptr<const OptionMeta> optionMetaFor(
        const ResolvedInstrument& resolved) const;

    [[nodiscard]] dhan::Segment defaultSegment() const noexcept;
    [[nodiscard]] std::optional<dhan::Segment> resolveSegment(
        std::string_view exchange) const noexcept;
    [[nodiscard]] std::optional<ResolvedInstrument> resolveInstrument(
        const vc::Instrument& instrument) const;
    [[nodiscard]] std::string instrumentTypeFor(
        dhan::Segment segment, const vc::Instrument& instrument) const;

    void runRestTask(std::function<void()> task);
    [[nodiscard]] bool hasActiveSubscriptions() const;

    // members
    DhanConfig m_config;

    std::atomic<bool> m_shutdown{false};
    std::atomic<bool> m_acceptingCallbacks{true};

    mutable std::mutex m_mutex;
    std::unordered_map<std::uint64_t, std::shared_ptr<Subscription>> m_subscriptions;
    std::unordered_set<std::uint64_t> m_cancelledGenerations;
    std::unordered_map<std::uint64_t, std::size_t> m_pendingHistory;
    std::unordered_map<std::string, std::unordered_set<std::uint64_t>> m_wireToGenerations;
    std::unordered_map<std::string, std::shared_ptr<common::DepthBook>> m_depthBooks;
    std::unordered_map<std::string, std::shared_ptr<const OptionMeta>> m_optionMetaByWire;
    std::unordered_map<std::string, vc::Instrument> m_underlyingByCode;
    std::unordered_map<std::string, ResolvedInstrument> m_resolvedBySymbol;
    std::unordered_map<std::string, std::string> m_instrumentTypeByWire;
    std::unordered_map<std::string, std::string> m_instrumentTypeBySymbol;
    std::vector<dhan::InstrumentRecord> m_catalog;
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
    bool m_restStop = false;

    // websocket
    dhan::DhanWebSocket m_ws;
    dhan::DhanWebSocket m_depthWs;
    dhan::DhanRest m_rest;
    std::mutex m_wsMutex;
    std::mutex m_depthWsMutex;
    std::atomic<bool> m_wsStarted{false};
    std::atomic<bool> m_depthWsStarted{false};
    std::atomic<std::size_t> m_activeDepthLevels{200};
    std::atomic<bool> m_autoDepthFallbackAttempted{false};

    // transport scratch (single socket callback thread)
    std::string m_feedKeyScratch;
    std::vector<std::shared_ptr<Subscription>> m_matchingSubscriptions;
    std::shared_ptr<common::DepthBook> m_matchingDepthBook;
};

} // namespace vc::brokers
