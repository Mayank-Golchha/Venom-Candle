// Fyers v3 broker adapter for Venom Candle.
//
// Child of vc::brokers::BrokerAdapter. Translates Fyers v3 REST and TBT
// messages into source-neutral `vc` types. No `vc` type is redefined.
//
//   - History: GET /data/history via libcurl (async, chunked, paced).
//   - Live ticks: the Data Socket SymbolUpdate stream. TBT frames remain the
//     source for 50-level depth and option-flow quote context.
//   - Depth: Fyers TBT protobuf socket, 50 real levels per side. Snapshots
//     replace the book; later packets are level-numbered, field-selective
//     diffs. No level is invented or padded.
//   - Options: NSE_CM/NSE_FO public symbol master for contracts and
//     /data/options-chain-v3 for Greeks.
//
// Authentication is host-configured (FyersCredentials); nothing is hardcoded;
// secrets are never logged.
//
// Broker id: "fyers". Display: "Fyers". Logo: brokers/fyers/Logo.png.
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

#include "FyersProtocol.h"
#include "FyersRest.h"
#include "FyersWebSocket.h"
#include "fyers_data_ws.h"

namespace vc::brokers {

// ---------------------------------------------------------------------------
// Configuration
// ---------------------------------------------------------------------------

struct FyersCredentials {
    std::string clientId;     // app id / client id, e.g. "SPXXXXE7-100"
    std::string secretKey;    // app secret (only needed for token exchange)
    std::string accessToken;  // daily token; bare token or "appId:token"
    std::string refreshToken; // optional daily renewal
    std::string authCode;     // optional one-time authorization code
    std::string redirectUri;  // optional OAuth redirect registered on the app
};

struct FyersConfig {
    FyersCredentials credentials;

    // Official production hosts (overridable for tests/proxies).
    std::string apiBaseUrl = "https://api-t1.fyers.in/api/v3";
    std::string dataBaseUrl = "https://api-t1.fyers.in/data";
    std::string tbtUrl = "https://api-t1.fyers.in/indus/home/tbtws";
    // Empty -> resolve through tbtUrl. Set explicitly for offline tests.
    std::string tbtSocketUrl;
    std::string tbtFallbackUrl = "wss://rtsocket-api.fyers.in/versova";
    std::string cmMasterUrl = "https://public.fyers.in/sym_details/NSE_CM.csv";
    std::string foMasterUrl = "https://public.fyers.in/sym_details/NSE_FO.csv";
    std::string mcxMasterUrl = "https://public.fyers.in/sym_details/MCX_COM.csv";

    std::string defaultExchange = "NSE";

    int historyRequestSpacingMs = 1000;
    int optionChainRequestSpacingMs = 1500;
    int historyMaxDaysDefault = 0; // 0 -> provider maximum for the resolution
    long restTimeoutSeconds = 30;
    long masterTimeoutSeconds = 120;

    // TBT plan limits: Standard 1 symbol/connection, Prime 5 symbols per
    // connection (15 total across 3 connections). Default to the Standard cap.
    std::size_t maxTbtSymbols = 1;

    int heartbeatSeconds = 10;
    int webSocketConnectTimeoutSeconds = 15;
    int reconnectInitialMs = 1000;
    int reconnectMaxMs = 30000;
    bool webSocketTlsVerifyPeer = true;
    std::string webSocketTlsCaPath;

    std::size_t restWorkerCount = 1;
};

// ---------------------------------------------------------------------------
// Adapter
// ---------------------------------------------------------------------------

class FyersAdapter final : public vc::brokers::BrokerAdapter {
public:
    explicit FyersAdapter(FyersConfig config = {});
    ~FyersAdapter() override; // calls shutdown()

    FyersAdapter(const FyersAdapter&) = delete;
    FyersAdapter& operator=(const FyersAdapter&) = delete;

    // ---- BrokerAdapter metadata ------------------------------------------
    [[nodiscard]] std::string_view brokerId() const noexcept override { return "fyers"; }
    [[nodiscard]] std::string_view displayName() const noexcept override { return "Fyers"; }
    [[nodiscard]] std::string_view logoPath() const noexcept override { return "brokers/fyers/Logo.svg"; }
    [[nodiscard]] BrokerCapabilities capabilities() const noexcept override {
        BrokerCapabilities caps;
        caps.maxBidDepth = fyers::kMaxDepthLevels;
        caps.maxAskDepth = fyers::kMaxDepthLevels;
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
        return m_config.maxTbtSymbols;
    }
    [[nodiscard]] std::size_t availableLiveSubscriptionSlots() const noexcept override;
    [[nodiscard]] int restLiveQuoteRequestsPerMinute() const noexcept override { return 10; }
    [[nodiscard]] std::size_t restLiveQuoteBatchSize() const noexcept override { return 50; }
    void requestRestLiveQuotes(std::vector<vc::Instrument> instruments,
                               RestLiveQuotesCallback callback) override;

    [[nodiscard]] vc::Instrument defaultChartInstrument() const override {
        return {"", "Reliance Industries", "NSE:RELIANCE-EQ", "NSE", false, false};
    }
    std::vector<vc::Instrument> chartInstruments() override;
    std::vector<vc::Instrument> searchInstruments() override { (void)chartInstruments(); return instruments(); }

    // ---- MarketDataSource -------------------------------------------------
    void requestHistory(const vc::MarketHistoryRequest& request, HistoryCallback callback) override;
    void subscribeLive(const std::string& symbol, std::uint64_t generation,
                       LiveCallback callback) override;
    void subscribeLive(const vc::Instrument& instrument, std::uint64_t generation,
                       LiveCallback callback) override;
    void unsubscribe(std::uint64_t generation) noexcept override;

    // ---- Authentication (host-driven; no hardcoded secrets) ---------------
    void setCredentials(FyersCredentials credentials);
    [[nodiscard]] FyersCredentials credentials() const;
    // Validates local credentials and, when an auth code/refresh token is the
    // only material available, performs the corresponding token exchange. The
    // TBT socket is opened lazily by the first subscription.
    bool connect();
    // POST /api/v3/token with grant_type=refresh_token.
    bool refreshAccessToken();
    void disconnect() noexcept override;
    void shutdown() noexcept override;
    [[nodiscard]] bool isShutdown() const noexcept { return m_shutdown.load(); }
    [[nodiscard]] const FyersConfig& config() const noexcept { return m_config; }

    // ---- credentials.json (broker-specific) ------------------------------
    static constexpr const char* kDefaultCredentialsPath = "brokers/fyers/credentials.json";
    bool loadCredentials(const std::string& path = kDefaultCredentialsPath);
    bool loadCredentialsFromJson(std::string_view json);
    bool connectWithCredentials(std::string_view json, std::string& error) override;
    [[nodiscard]] std::string lastCredentialError() const;

    // ---- Instrument catalog ----------------------------------------------
    // Downloads/caches NSE_CM.csv and NSE_FO.csv. Returns instrument count.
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
        std::string ticker;
        std::string alias; // fyToken when available
        std::atomic<bool> active{true};
        std::mutex callbackMutex;
        LiveCallback callback;
        std::shared_ptr<const OptionMeta> option;
        std::mutex dataVolumeMutex;
        bool hasDataVolume = false;
        std::uint64_t lastDataVolume = 0;
        // TBT transport thread writes these option-flow change markers.
        bool hasLastQuote = false;
        double lastPrice = 0.0;
        std::uint64_t lastVolume = 0;
        std::uint32_t lastQuantity = 0;
        std::uint64_t lastSequence = 0;
        std::int64_t lastTimestampNs = 0;
    };

    struct HistoryJob {
        vc::MarketHistoryRequest request;
        HistoryCallback callback;
    };

    struct HistoryFinish {
        FyersAdapter& owner;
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
    void removeLiveSubscription(std::uint64_t generation) noexcept;
    void promotePrimaryLocked();

    void ensureWebSocket();
    void stopWebSocket();
    void stopWebSocketIfIdle();
    void ensureDataWebSocket();
    void stopDataWebSocket();
    void subscribeDataSymbols();
    void restartDataWebSocket();
    void requestDataWebSocketRestart();
    void sendSubscription(const std::string& ticker, bool subscribe);
    std::vector<std::string> buildSubscribePayloads() const;
    void onWsBinary(std::span<const std::byte> data);
    void onWsText(std::string_view text);
    void onDataSocketText(std::string_view text);
    void handleSymbolUpdate(std::string_view text);
    static void dataWsMessage(fyers_data_ws_t* ws, const char* message);
    static void dataWsError(fyers_data_ws_t* ws, const char* error);
    static void dataWsConnect(fyers_data_ws_t* ws);
    static void dataWsClose(fyers_data_ws_t* ws, const char* reason);
    static bool feedVisitor(void* context, const fyers::Feed& feed, bool snapshot);
    void handleFeed(const fyers::Feed& feed, bool snapshot);
    void emitTick(const std::shared_ptr<Subscription>& subscription, const vc::Tick& tick);
    void publishDepth(std::span<const vc::MarketDepthLevel> levels, vc::TimestampNs timestamp = 0);

    void runHistory(HistoryJob job);
    bool fetchCandlesChunked(const vc::MarketHistoryRequest& request,
                             const std::string& ticker,
                             const fyers::Resolution& resolution,
                             std::int64_t fromNs, std::int64_t toNs,
                             std::uint64_t generation,
                             std::vector<vc::Candle>& out);
    bool throttleHistory(std::uint64_t generation);

    std::size_t downloadInstrumentCatalog();
    void rebuildCatalogIndexes();
    std::shared_ptr<const OptionMeta> optionMetaFor(const vc::Instrument& instrument) const;

    void runRestTask(std::function<void()> task);
    [[nodiscard]] bool hasActiveSubscriptions() const;

    // members
    FyersConfig m_config;

    std::atomic<bool> m_shutdown{false};
    std::atomic<bool> m_acceptingCallbacks{true};

    mutable std::mutex m_mutex;
    std::unordered_map<std::uint64_t, std::shared_ptr<Subscription>> m_subscriptions;
    std::unordered_set<std::uint64_t> m_cancelledGenerations;
    std::unordered_map<std::uint64_t, std::size_t> m_pendingHistory;
    std::unordered_map<std::string, std::unordered_set<std::uint64_t>> m_tickerToGenerations;
    std::unordered_map<std::string, std::string> m_aliasToTicker; // fyToken -> ticker
    std::unordered_map<std::string, std::shared_ptr<common::DepthBook>> m_depthBooks;
    std::unordered_map<std::string, std::shared_ptr<const OptionMeta>> m_optionMetaByTicker;
    std::unordered_map<std::string, vc::Instrument> m_underlyingByCode;
    std::vector<fyers::SymbolRecord> m_catalog;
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
    fyers::FyersWebSocket m_ws;
    fyers_data_ws_t* m_dataWs = nullptr;
    fyers::FyersRest m_rest;
    std::mutex m_wsMutex;
    std::atomic<bool> m_wsStarted{false};
    std::string m_resolvedTbtUrl;
    std::mutex m_dataWsMutex;
    std::mutex m_dataWsCallbackMutex;
    std::mutex m_dataWsApiMutex;
    std::atomic<bool> m_dataWsStarted{false};
    std::atomic<bool> m_dataWsReady{false};
    std::atomic<bool> m_dataWsRestartQueued{false};

    // transport scratch (single socket callback thread)
    std::string m_feedKeyScratch;
    std::string m_feedTickerScratch;
    std::vector<std::shared_ptr<Subscription>> m_matchingSubscriptions;
    std::shared_ptr<common::DepthBook> m_matchingDepthBook;
    std::vector<std::optional<double>> m_noScratch;
};

} // namespace vc::brokers
