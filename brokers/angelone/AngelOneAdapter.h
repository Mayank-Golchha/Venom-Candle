// Angel One SmartAPI broker adapter for Venom Candle.
//
// Child of vc::brokers::BrokerAdapter. Translates Angel One SmartAPI messages
// into source-neutral `vc` types. No `vc` type is redefined.
//
//   - History: REST `getCandleData` via libcurl (async, chunked, rate-limited,
//     instrument lookup via `searchScrip` when no token is supplied).
//   - Live: SmartStream V2 WebSocket (Snap Quote mode 3; LTP/Quote/DEPTH
//     supported), portable Boost.Beast transport, heartbeat, reconnect with
//     re-subscribe, no callbacks after unsubscribe/shutdown.
//   - Options: OI on stream -> vc::OptionQuoteUpdate; REST `optionGreek` ->
//     vc::OptionQuoteUpdate + vc::OptionGreeks.
//   - Depth: complete N-level snapshot -> publishMarketDepth (mode-3 best-five
//     N=5, mode-4 depth-20 N=20).
//
// Authentication is fully host-configured (AngelOneCredentials); nothing is
// hardcoded; secrets are never logged.
//
// Broker id: "angelone". Display: "Angel One". Logo: brokers/angelone/logo.svg.
#pragma once

#include <atomic>
#include <chrono>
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

#include "AngelOneProtocol.h"
#include "AngelOneRest.h"
#include "AngelOneWebSocket.h"

namespace vc::brokers {

// ---------------------------------------------------------------------------
// Configuration
// ---------------------------------------------------------------------------

struct AngelOneCredentials {
    std::string apiKey;       // SmartAPI app key (X-PrivateKey / x-api-key); NOT a trading password
    std::string clientCode;   // Angel One trading account id
    std::string jwtToken;     // Bearer JWT from login
    std::string refreshToken; // optional, for renewal
    std::string feedToken;    // SmartStream feed token from login
};

struct AngelOneConfig {
    AngelOneCredentials credentials;

    // SmartAPI endpoints (overridable; defaults are official production).
    std::string restBaseUrl = "https://apiconnect.angelone.in";
    std::string webSocketUrl = "wss://smartapisocket.angelone.in/smart-stream";
    std::string scripMasterUrl =
        "https://margincalculator.angelone.in/OpenAPI_File/files/OpenAPIScripMaster.json";

    // Required non-secret client identification headers (SmartAPI docs).
    std::string clientLocalIp = "127.0.0.1";
    std::string clientPublicIp = "127.0.0.1";
    std::string macAddress = "00:00:00:00:00:00";

    // SmartStream mode: 1 LTP, 2 QUOTE, 3 SNAP_QUOTE,
    // 4 DEPTH-20 (no live trades in mode 4; official SDK). Snap Quote is the
    // default because it includes last-traded quantity for volume/footprints.
    int webSocketMode = 3;

    // Live exchange when vc::Instrument::exchange is empty. NSE default.
    std::string defaultExchange = "NSE";

    // Historical rate limiting. Angel One publishes higher limits, but its
    // history endpoint may apply stricter account/IP throttles in practice.
    int historyRequestSpacingMs = 1500;  // conservative floor: at most 40/minute
    int historyMaxDaysDefault = 0;       // 0 -> use interval max; "full history" window
    long restTimeoutSeconds = 30;
    long scripMasterTimeoutSeconds = 120;
    // SmartStream V2 documents a maximum of 1,000 distinct tokens per session.
    std::size_t maxWebSocketTokens = 1000;
    // optionGreek is limited to one request per second (per client code).
    int optionGreekRequestSpacingMs = 1000;

    // Reconnect / heartbeat (official SmartStream rules).
    int heartbeatSeconds = 30;
    int webSocketConnectTimeoutSeconds = 15;
    int reconnectInitialMs = 1000;
    int reconnectMaxMs = 30000;
    bool webSocketTlsVerifyPeer = true;
    std::string webSocketTlsCaPath;

    // Concurrency.
    std::size_t restWorkerCount = 1;
};

// ---------------------------------------------------------------------------
// Adapter
// ---------------------------------------------------------------------------

class AngelOneAdapter final : public vc::brokers::BrokerAdapter {
public:
    explicit AngelOneAdapter(AngelOneConfig config = {});
    ~AngelOneAdapter() override; // calls shutdown()

    AngelOneAdapter(const AngelOneAdapter&) = delete;
    AngelOneAdapter& operator=(const AngelOneAdapter&) = delete;

    // ---- BrokerAdapter metadata ------------------------------------------
    [[nodiscard]] std::string_view brokerId() const noexcept override { return "angelone"; }
    [[nodiscard]] std::string_view displayName() const noexcept override { return "Angel One"; }
    [[nodiscard]] std::string_view logoPath() const noexcept override { return "brokers/angelone/logo.svg"; }
    [[nodiscard]] BrokerCapabilities capabilities() const noexcept override {
        BrokerCapabilities caps;
        // Mode 4 (DEPTH-20) publishes 20 real levels per side; mode 3
        // (SNAP_QUOTE) publishes up to five. The adapter never pads.
        caps.maxBidDepth = 20;
        caps.maxAskDepth = 20;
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
        return m_config.maxWebSocketTokens;
    }
    [[nodiscard]] std::size_t availableLiveSubscriptionSlots() const noexcept override;
    [[nodiscard]] int restLiveQuoteRequestsPerMinute() const noexcept override { return 10; }
    [[nodiscard]] std::size_t restLiveQuoteBatchSize() const noexcept override { return 50; }
    void requestRestLiveQuotes(std::vector<vc::Instrument> instruments,
                               RestLiveQuotesCallback callback) override;
    [[nodiscard]] vc::Instrument defaultChartInstrument() const override {
        return {"", "Reliance Industries", "RELIANCE-EQ", "NSE", false, false};
    }
    std::vector<vc::Instrument> chartInstruments() override;
    std::vector<vc::Instrument> searchInstruments() override { (void)chartInstruments(); return instruments(); }

    // ---- MarketDataSource -------------------------------------------------
    // Returns promptly; callback invoked exactly once on a background thread.
    // `request.generation` is passed back unchanged. Requests are cancellable
    // via unsubscribe(request.generation); `success=false` on any failure.
    void requestHistory(const vc::MarketHistoryRequest& request, HistoryCallback callback) override;

    // Symbol-only overload: minimal instrument; token is resolved via
    // searchScrip (async) when symbol isn't already a numeric token. Exchange
    // defaults to `defaultExchange`. NOTE: prefer the Instrument overload for
    // Angel One, which needs exchange + stable token.
    void subscribeLive(const std::string& symbol, std::uint64_t generation, LiveCallback callback) override;

    // Instrument overload (used by Chart::setMarket through BrokerManager):
    // uses Instrument::exchange + Instrument::id (symboltoken). When `id` is
    // empty a token is resolved via libcurl searchScrip. Instrument::id keeps
    // the broker's stable token; it is not rewritten.
    void subscribeLive(const vc::Instrument& instrument, std::uint64_t generation, LiveCallback callback) override;

    // Stop all further callbacks for `generation`; cancel pending history;
    // unsubscribe WebSocket tokens no longer needed. Reconnects never revive
    // cancelled generations. noexcept.
    void unsubscribe(std::uint64_t generation) noexcept override;

    // ---- Authentication (host-driven; no hardcoded secrets) ---------------
    void setCredentials(AngelOneCredentials credentials);
    [[nodiscard]] AngelOneCredentials credentials() const;
    // POST loginByPassword; on success stores jwtToken/refreshToken/feedToken
    // and connects SmartStream if there are active subscriptions. Blocking
    // (one REST call). `password`/generated `totp` are not stored. Returns success.
    bool loginWithPassword(const std::string& clientCode, const std::string& password, const std::string& totp);
    // POST generateTokens with refreshToken; refreshes jwtToken/feedToken.
    bool renewToken();
    [[nodiscard]] const AngelOneConfig& config() const noexcept { return m_config; }

    // ---- credentials.json (broker-specific) ------------------------------
    // Parses the broker credential file and applies it to this adapter. The
    // file is local configuration and is ignored by source control; never log
    // its contents. Returns false on unreadable/invalid JSON or missing
    // required fields (`api_key`, `client_code`).
    static constexpr const char* kDefaultCredentialsPath =
        "brokers/angelone/credentials.json";
    bool loadCredentials(const std::string& path = kDefaultCredentialsPath);
    bool loadCredentialsFromJson(std::string_view json);
    bool connectWithCredentials(std::string_view json, std::string& error) override;
    // Diagnostic only; never contains secret values.
    [[nodiscard]] std::string lastCredentialError() const;

    // Establish authentication: uses loaded jwt/feed tokens, or performs a
    // password+TOTP login generated from `totp_secret` when needed. The
    // WebSocket is opened lazily by the first subscription. Blocking at most
    // one REST call.
    bool connect();
    // Stop the live WebSocket transport without tearing down worker threads.
    // Existing subscriptions stay registered and resume on the next connect
    // (or the next subscribe call). Safe to call repeatedly.
    void disconnect() noexcept override;
    void logLiveSubscriptionState(std::string_view context) const override;

    // ---- Instrument lookup ------------------------------------------------
    // Blocking searchScrip; prefer letting subscribeLive resolve async. Uses libcurl.
    std::optional<vc::Instrument> lookupInstrument(const std::string& exchange, const std::string& symbol);
    void registerInstrument(const vc::Instrument& instrument); // seed token registry
    // Download scrip master via libcurl and index it. Returns instrument count.
    std::size_t refreshInstrumentCatalog();
    void requestOptionInstruments(const std::vector<vc::Instrument>& underlyings,
                                  OptionInstrumentsCallback callback) override;
    void requestOptionGreeks(const vc::Instrument& underlying, vc::TimestampNs expiry) override;
    [[nodiscard]] std::vector<vc::Instrument> instruments() const;

    // ---- Option data ------------------------------------------------------
    // Async REST `optionGreek`. Publishes vc::OptionQuoteUpdate (+vc::OptionGreeks)
    // for every strike via protected helpers. underlying name e.g. "BANKNIFTY";
    // expiryDateAngelOne "DDMMMYYYY" (e.g. 25JAN2024). `underlyingKey` fills
    // OptionContractKey::underlying (use Instrument::cacheKey()).
    void requestOptionGreeks(const std::string& underlyingName,
                             const std::string& expiryDateAngelOne,
                             std::string underlyingKey = {});

    // ---- Shutdown ---------------------------------------------------------
    void shutdown() noexcept override;
    [[nodiscard]] bool isShutdown() const noexcept { return m_shutdown.load(); }

private:
    struct TokenInfo {
        int exchangeType = 1;
        std::string token;
        std::string exchange;      // Angel One rest segment
        std::string symbol;        // trading symbol
        std::string name;          // underlying name
        std::string instrumentType;
        bool isOption = false;
        vc::OptionRight right = vc::OptionRight::Call;
        double strike = 0.0;
        std::optional<std::int64_t> expiryNs;
        std::string underlying;    // underlying name
        std::string underlyingKey; // OptionContractKey::underlying
        vc::Instrument instrument; // full vc instrument if known
    };

    struct Subscription {
        std::uint64_t generation = 0;
        vc::Instrument instrument;
        int exchangeType = 1;
        std::string token;
        std::string key; // "exchangeType:token"
        std::atomic<bool> active{true};
        LiveCallback callback;
        // trade/snapshot dedup state (single transport thread writes)
        std::int64_t lastSequence = -1;
        bool hasLastSequence = false;
        double lastPrice = 0.0;
        std::int64_t lastVolume = -1;
        std::int64_t lastQuantity = -1;
        std::int64_t lastTimestampMs = -1;
    };

    struct HistoryJob {
        vc::MarketHistoryRequest request;
        HistoryCallback callback;
    };

    // RAII: releases the generation's pending-history marker on every exit.
    struct HistoryFinish {
        AngelOneAdapter& owner;
        std::uint64_t generation;
        ~HistoryFinish() { owner.finishHistory(generation); }
    };

    // ---- internals --------------------------------------------------------
    void startWorkers();
    void historyWorker();
    void restWorker(); // async token resolution + scrip master + optionGreeks
    bool cancelled(std::uint64_t generation) const;
    std::shared_ptr<Subscription> findSubscription(std::uint64_t generation) const;

    void subscribeInternal(const vc::Instrument& instrument, std::uint64_t generation, LiveCallback callback);
    void resolveTokenAsync(std::shared_ptr<Subscription> sub);
    void finalizeToken(std::shared_ptr<Subscription> sub, std::string token, int exchangeType);
    void dropTokenRef(const std::string& key, std::uint64_t generation);
    void removeLiveSubscription(std::uint64_t generation) noexcept;
    void finishHistory(std::uint64_t generation) noexcept;

    std::vector<std::string> buildSubscribePayloads() const; // for WS (re)subscribe
    void wsSendSubscribe(const std::string& key, int exchangeType, const std::string& token, bool subscribe);
    void ensureWebSocket();
    void stopWebSocket();

    void onWsBinary(std::span<const std::byte> data);
    void onWsText(std::string_view text);
    void emitTick(const std::shared_ptr<Subscription>& sub, const vc::Tick& tick);
    void publishDepth(std::span<const vc::MarketDepthLevel> levels);

    // history
    void runHistory(HistoryJob job);
    bool fetchCandlesChunked(const vc::MarketHistoryRequest& request,
                             const std::string& exchange, const std::string& token,
                             const angelone::CandleInterval& interval,
                             std::int64_t fromNs, std::int64_t toNs,
                             std::uint64_t generation,
                             std::vector<vc::Candle>& out,
                             bool& retryable);
    bool throttleCandleRequest(std::uint64_t generation);
    std::size_t downloadInstrumentCatalog();

    // token registry
    std::string resolveTokenBlocking(const vc::Instrument& instrument); // called on rest thread
    std::string lookupTokenLocal(std::string_view exchange, std::string_view symbol) const;
    TokenInfo makeTokenInfo(const vc::Instrument& instrument, int exchangeType, const std::string& token) const;
    std::shared_ptr<const TokenInfo> findTokenInfo(const std::string& key) const;
    [[nodiscard]] bool hasActiveSubscriptions() const;
    static void wipeSecret(std::string& value) noexcept;

    // members
    AngelOneConfig m_config;

    std::atomic<bool> m_shutdown{false};
    std::atomic<bool> m_acceptingCallbacks{true};

    mutable std::mutex m_mutex;                       // subs + token maps + cancelled
    std::unordered_map<std::uint64_t, std::shared_ptr<Subscription>> m_subscriptions;
    std::unordered_set<std::uint64_t> m_cancelledGenerations;
    std::unordered_map<std::uint64_t, std::size_t> m_pendingHistory; // in-flight history per generation
    std::unordered_map<std::string, std::unordered_set<std::uint64_t>> m_tokenToGenerations; // key->gens
    std::unordered_map<std::string, std::shared_ptr<const TokenInfo>> m_tokenRegistry; // key -> info
    std::unordered_map<std::string, std::string> m_symbolToToken; // "EXCHANGE:SYMBOL" -> token
    std::unordered_map<std::string, std::string> m_optionUnderlyingKeys; // upper-case symbol key -> chart key
    std::vector<vc::Instrument> m_scripCatalog;
    std::mutex m_catalogLoadMutex;
    std::condition_variable m_catalogLoadCv;
    bool m_catalogLoading = false;
    bool m_catalogAttempted = false;

    // credentials (local file; secrets are never logged and are wiped after use)
    mutable std::mutex m_credMutex;
    std::string m_lastCredentialError;
    std::string m_password;
    std::string m_totpSecret;

    // history worker
    std::thread m_historyThread;
    std::mutex m_historyMutex;
    std::condition_variable m_historyCv;
    std::deque<HistoryJob> m_historyQueue;
    bool m_historyStop = false;

    // Shared reusable pacing helpers.
    common::RateLimiter m_candleLimiter;
    common::RateLimiter m_restQuoteLimiter;
    common::RateLimiter m_optionGreekLimiter;

    // async rest worker
    std::vector<std::thread> m_restThreads;
    std::mutex m_restMutex;
    std::condition_variable m_restCv;
    std::deque<std::function<void()>> m_restQueue;
    bool m_restStop = false;

    // websocket
    angelone::AngelOneWebSocket m_ws;
    angelone::AngelOneRest m_rest;             // REST client
    std::mutex m_wsMutex;
    std::atomic<bool> m_wsStarted{false};

    mutable std::atomic<std::uint64_t> m_correlationCounter{0};

    // scratch (transport thread only; avoids per-packet allocations)
    common::DepthBook m_depthBook;
    std::vector<vc::MarketDepthLevel> m_depthScratch;
    std::vector<std::shared_ptr<Subscription>> m_subsScratch;
    std::string m_keyScratch;
};

} // namespace vc::brokers
