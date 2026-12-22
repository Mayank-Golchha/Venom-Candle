// Groww Trading API broker adapter for Venom Candle.
//
// Child of vc::brokers::BrokerAdapter. Translates Groww REST market data into
// source-neutral `vc` types. No `vc` type is redefined.
//
//   - History: GET /v1/historical/candles (async, chunked, paced). Other
//     timeframes are re-bucketed from the nearest native interval.
//   - Live ticks: documented /v1/live-data/ltp polling in paced batches of 50.
//     Groww's push feed is NATS-over-WebSocket with Ed25519 session keys and
//     protobuf payloads; this adapter deliberately uses the public REST feed so
//     it needs no SDK-side handshake and stays inside the documented rate
//     limits.
//   - Depth: /v1/live-data/quote for the primary subscription, five real
//     levels per side. Nothing is invented or padded.
//   - Options: the public instrument master for contracts, the option-chain
//     endpoint for quotes and Greeks (delta, gamma, theta, vega, rho, IV).
//   - REST fallback: /v1/live-data/ltp in batches of 50 for symbols beyond the
//     live budget.
//
// Authentication is host-configured (GrowwCredentials); nothing is hardcoded
// and secrets are never logged. Supply a daily access token, or an API key plus
// secret/TOTP secret and let connect() mint one.
//
// Broker id: "groww". Display: "Groww". Logo: brokers/groww/logo.svg.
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

#include "GrowwProtocol.h"
#include "GrowwRest.h"

namespace vc::brokers {

// ---------------------------------------------------------------------------
// Configuration
// ---------------------------------------------------------------------------

struct GrowwCredentials {
    std::string apiKey;      // Groww API key
    std::string apiSecret;   // used to mint an access token (approval flow)
    std::string accessToken; // daily bearer token
    std::string totpSecret;  // optional Base32 TOTP secret (TOTP flow)
    std::string userId;      // optional metadata
};

struct GrowwConfig {
    GrowwCredentials credentials;

    // Official production hosts (overridable for tests/proxies).
    std::string apiBaseUrl = "https://api.groww.in";
    std::string instrumentsUrl =
        "https://growwapi-assets.groww.in/instruments/instrument.csv";
    std::string loginUrl = "https://groww.in/trade-api/api-keys";

    std::string defaultExchange = "NSE";

    // Groww allows 10 Live Data requests/second and 300/minute. The LTP and
    // quote endpoints share that bucket, so one pacer covers both.
    int historyRequestSpacingMs = 200;
    int restQuoteRequestSpacingMs = 120;
    int optionChainRequestSpacingMs = 300;

    // How often the live worker starts a new polling pass, and how often the
    // primary subscription refreshes full quote/depth data.
    int livePollIntervalMs = 1'000;
    int depthRefreshIntervalMs = 1'500;

    long restTimeoutSeconds = 30;
    long masterTimeoutSeconds = 180;

    // Groww documents 1000 live subscriptions per session.
    std::size_t maxInstrumentsPerConnection = groww::kMaxLiveSubscriptions;

    std::size_t restWorkerCount = 1;

    // When true, connect() calls GET /v1/user/detail to verify a supplied token.
    bool validateTokenOnConnect = false;

    // 0 -> one endpoint window for the resolution, using Groww's per-request
    // day caps. Longer explicit requests are still chunked automatically.
    int historyMaxDaysDefault = 0;
};

// ---------------------------------------------------------------------------
// Adapter
// ---------------------------------------------------------------------------

class GrowwAdapter final : public vc::brokers::BrokerAdapter {
public:
    explicit GrowwAdapter(GrowwConfig config = {});
    ~GrowwAdapter() override; // calls shutdown()

    GrowwAdapter(const GrowwAdapter&) = delete;
    GrowwAdapter& operator=(const GrowwAdapter&) = delete;

    // ---- BrokerAdapter metadata ------------------------------------------
    [[nodiscard]] std::string_view brokerId() const noexcept override { return "groww"; }
    [[nodiscard]] std::string_view displayName() const noexcept override { return "Groww"; }
    [[nodiscard]] std::string_view logoPath() const noexcept override {
        return "brokers/groww/logo.svg";
    }
    [[nodiscard]] BrokerCapabilities capabilities() const noexcept override {
        BrokerCapabilities caps;
        caps.maxBidDepth = groww::kMaxDepthLevels;
        caps.maxAskDepth = groww::kMaxDepthLevels;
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
        caps.supportsReconnect = false; // REST polling, no persistent socket
        caps.supportsBinaryProtocol = false;
        caps.supportsJsonProtocol = true;
        return caps;
    }
    [[nodiscard]] std::size_t maxLiveSubscriptions() const noexcept override {
        return m_config.maxInstrumentsPerConnection;
    }
    [[nodiscard]] std::size_t availableLiveSubscriptionSlots() const noexcept override;
    [[nodiscard]] int restLiveQuoteRequestsPerMinute() const noexcept override { return 120; }
    [[nodiscard]] std::size_t restLiveQuoteBatchSize() const noexcept override {
        return groww::kMaxInstrumentsPerLtpRequest;
    }
    void requestRestLiveQuotes(std::vector<vc::Instrument> instruments,
                               RestLiveQuotesCallback callback) override;

    [[nodiscard]] vc::Instrument defaultChartInstrument() const override {
        vc::Instrument instrument;
        instrument.id = "NSE-RELIANCE";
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
    void setCredentials(GrowwCredentials credentials);
    [[nodiscard]] GrowwCredentials credentials() const;
    // Uses an existing access token, or mints one from api_key + secret/TOTP.
    // The polling worker starts lazily with the first subscription.
    bool connect();
    // Mints a fresh access token from the configured API key.
    bool generateAccessToken();
    [[nodiscard]] std::string loginUrl() const;
    void disconnect() noexcept override;
    void shutdown() noexcept override;
    [[nodiscard]] bool isShutdown() const noexcept { return m_shutdown.load(); }
    [[nodiscard]] const GrowwConfig& config() const noexcept { return m_config; }

    // ---- credentials.json (broker-specific) ------------------------------
    static constexpr const char* kDefaultCredentialsPath =
        "brokers/groww/credentials.json";
    bool loadCredentials(const std::string& path = kDefaultCredentialsPath);
    bool loadCredentialsFromJson(std::string_view json);
    bool connectWithCredentials(std::string_view json, std::string& error) override;
    [[nodiscard]] std::string lastCredentialError() const;

    // ---- Instrument catalog ----------------------------------------------
    // Downloads/caches the public instrument master. Returns the number of
    // records parsed.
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

    struct ResolvedInstrument {
        std::string growwSymbol;
        std::string exchange;      // NSE, BSE
        std::string segment;       // CASH, FNO
        std::string tradingSymbol;
        std::string exchangeToken;
        std::string instrumentType;
        bool isIndex = false;
    };

    struct Subscription {
        std::uint64_t generation = 0;
        vc::Instrument instrument;
        ResolvedInstrument resolved;
        std::string key; // quoteKey(exchange, tradingSymbol)
        std::atomic<bool> active{true};
        LiveCallback callback;
        std::shared_ptr<const OptionMeta> option;
        // Single polling thread writes these.
        bool hasLastQuote = false;
        bool previousCloseAttempted = false;
        double lastPrice = 0.0;
        double lastBid = 0.0;
        double lastAsk = 0.0;
        double previousClose = 0.0;
        std::int64_t lastTimestampNs = 0;
        std::int64_t lastTradeTimeNs = 0;
    };

    struct HistoryJob {
        vc::MarketHistoryRequest request;
        HistoryCallback callback;
    };

    struct HistoryFinish {
        GrowwAdapter& owner;
        std::uint64_t generation;
        ~HistoryFinish() { owner.finishHistory(generation); }
    };

    // ---- internals --------------------------------------------------------
    void startWorkers();
    void historyWorker();
    void restWorker();
    void liveWorker();
    void pollLiveOnce();
    void pollDepth(std::uint64_t primaryGeneration);
    bool cancelled(std::uint64_t generation) const;
    void finishHistory(std::uint64_t generation) noexcept;

    void subscribeInternal(const vc::Instrument& instrument, std::uint64_t generation,
                           LiveCallback callback);
    void subscribeResolved(const vc::Instrument& instrument,
                           const ResolvedInstrument& resolved,
                           std::uint64_t generation, LiveCallback callback);
    void removeLiveSubscription(std::uint64_t generation) noexcept;
    void promotePrimaryLocked();

    void emitTick(const std::shared_ptr<Subscription>& subscription,
                  const vc::Tick& tick);
    void emitQuoteData(const std::shared_ptr<Subscription>& subscription,
                       const groww::GrowwRest::RestQuote& quote);
    void publishDepth(std::span<const vc::MarketDepthLevel> levels);

    void runHistory(HistoryJob job);
    bool fetchCandlesChunked(const ResolvedInstrument& resolved,
                             const groww::Resolution& resolution,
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
    [[nodiscard]] std::int64_t nearestExpiryFor(const std::string& code) const;

    [[nodiscard]] std::string defaultExchange() const noexcept;
    [[nodiscard]] bool catalogEmpty() const;
    [[nodiscard]] std::optional<ResolvedInstrument> resolveInstrument(
        const vc::Instrument& instrument) const;

    void runRestTask(std::function<void()> task);
    [[nodiscard]] bool hasActiveSubscriptions() const;

    // members
    GrowwConfig m_config;

    std::atomic<bool> m_shutdown{false};
    std::atomic<bool> m_acceptingCallbacks{true};

    mutable std::mutex m_mutex;
    std::unordered_map<std::uint64_t, std::shared_ptr<Subscription>> m_subscriptions;
    std::unordered_set<std::uint64_t> m_cancelledGenerations;
    std::unordered_map<std::uint64_t, std::size_t> m_pendingHistory;
    std::unordered_map<std::string, std::unordered_set<std::uint64_t>> m_keyToGenerations;
    std::unordered_map<std::string, std::shared_ptr<common::DepthBook>> m_depthBooks;
    std::unordered_map<std::string, std::shared_ptr<const OptionMeta>> m_optionMetaByGrowwSymbol;
    std::unordered_map<std::string, vc::Instrument> m_underlyingByCode;
    std::unordered_map<std::string, ResolvedInstrument> m_resolvedByGrowwSymbol;
    std::unordered_map<std::string, ResolvedInstrument> m_resolvedBySymbol;
    std::unordered_map<std::string, ResolvedInstrument> m_resolvedBySymbolOnly;
    std::unordered_map<std::string, vc::Instrument> m_instrumentByGrowwSymbol;
    std::unordered_map<std::string, std::string> m_instrumentTypeByGrowwSymbol;
    std::vector<groww::InstrumentRecord> m_catalog;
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

    // async REST worker (catalog, option chain)
    std::vector<std::thread> m_restThreads;
    std::mutex m_restMutex;
    std::condition_variable m_restCv;
    std::deque<std::function<void()>> m_restQueue;
    std::atomic<bool> m_restStop{false};

    // live polling worker
    std::thread m_liveThread;
    std::mutex m_liveMutex;
    std::condition_variable m_liveCv;
    std::atomic<std::int64_t> m_lastDepthQuoteNs{0};

    groww::GrowwRest m_rest;
};

} // namespace vc::brokers
