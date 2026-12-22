#include "FyersAdapter.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <mutex>
#include <sstream>
#include <unordered_map>
#include <utility>

#include "brokers/BrokerInstrumentMasterCache.h"
#include "brokers/common/HistoryUtils.h"
#include "brokers/common/JsonHelpers.h"
#include "brokers/common/Totp.h"
#include "nlohmann/json.hpp"
#include "utils/Log.h"

namespace vc::brokers {

namespace {

constexpr std::int64_t kNsPerSecond = 1'000'000'000ll;
constexpr std::int64_t kSecondsPerDay = 86'400ll;
constexpr const char* kCmCacheKey = "fyers_cm";
constexpr const char* kFoCacheKey = "fyers_fo";
constexpr const char* kMcxCacheKey = "fyers_mcx";

std::mutex g_dataWsAdaptersMutex;
std::unordered_map<fyers_data_ws_t*, FyersAdapter*> g_dataWsAdapters;
std::once_flag g_fyersSdkInit;

std::int64_t nowNs() noexcept {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::string upperAscii(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const unsigned char ch : text)
        out.push_back(static_cast<char>(std::toupper(ch)));
    return out;
}

std::string trimCopy(std::string_view text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())))
        text.remove_prefix(1);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
        text.remove_suffix(1);
    return std::string(text);
}

std::optional<double> jsonOptDouble(const nlohmann::json& object, const char* key) {
    if (!object.is_object() || !object.contains(key)) return std::nullopt;
    const auto& value = object[key];
    if (value.is_number()) {
        const double parsed = value.get<double>();
        return std::isfinite(parsed) ? std::optional<double>(parsed) : std::nullopt;
    }
    if (value.is_string()) {
        try {
            const double parsed = std::stod(value.get<std::string>());
            return std::isfinite(parsed) ? std::optional<double>(parsed) : std::nullopt;
        } catch (...) {
            return std::nullopt;
        }
    }
    return std::nullopt;
}

std::string firstNonEmpty(const nlohmann::json& object, const char* a, const char* b) {
    std::string value = common::text(object, a);
    if (value.empty() && b != nullptr) value = common::text(object, b);
    return trimCopy(value);
}

std::string maskClientId(std::string_view clientId) {
    if (clientId.size() <= 4) return std::string(clientId.size(), '*');
    return std::string(clientId.substr(0, 2)) + "***" +
           std::string(clientId.substr(clientId.size() - 2));
}

} // namespace

// ---------------------------------------------------------------------------
// Lifecycle
// ---------------------------------------------------------------------------

FyersAdapter::FyersAdapter(FyersConfig config)
    : m_config(std::move(config)) {
    m_historyLimiter.setInterval(
        std::chrono::milliseconds(std::max(0, m_config.historyRequestSpacingMs)));
    const int quoteRate = restLiveQuoteRequestsPerMinute();
    m_restQuoteLimiter.setInterval(quoteRate > 0
        ? std::chrono::milliseconds(60'000 / quoteRate)
        : std::chrono::milliseconds(0));
    m_optionChainLimiter.setInterval(
        std::chrono::milliseconds(std::max(0, m_config.optionChainRequestSpacingMs)));

    fyers::FyersRest::Endpoints endpoints;
    endpoints.apiBaseUrl = m_config.apiBaseUrl;
    endpoints.dataBaseUrl = m_config.dataBaseUrl;
    endpoints.tbtUrl = m_config.tbtUrl;
    endpoints.cmMasterUrl = m_config.cmMasterUrl;
    endpoints.foMasterUrl = m_config.foMasterUrl;
    endpoints.mcxMasterUrl = m_config.mcxMasterUrl;
    m_rest.setEndpoints(std::move(endpoints));
    m_rest.timeoutSeconds = m_config.restTimeoutSeconds;

    fyers::FyersRest::Credentials restCreds;
    restCreds.clientId = m_config.credentials.clientId;
    restCreds.secretKey = m_config.credentials.secretKey;
    restCreds.accessToken = m_config.credentials.accessToken;
    restCreds.refreshToken = m_config.credentials.refreshToken;
    m_rest.setCredentials(std::move(restCreds));

    startWorkers();
}

FyersAdapter::~FyersAdapter() {
    shutdown();
}

void FyersAdapter::startWorkers() {
    m_historyThread = std::thread([this] { historyWorker(); });
    const std::size_t restCount = std::max<std::size_t>(1, m_config.restWorkerCount);
    m_restThreads.reserve(restCount);
    for (std::size_t i = 0; i < restCount; ++i) {
        m_restThreads.emplace_back([this] { restWorker(); });
    }
}

void FyersAdapter::disconnect() noexcept {
    stopWebSocket();
    {
        std::lock_guard lock(m_mutex);
        for (auto& [generation, sub] : m_subscriptions) {
            m_cancelledGenerations.insert(generation);
            if (sub) {
                sub->active.store(false);
                std::lock_guard callbackLock(sub->callbackMutex);
                sub->callback = {};
            }
        }
        m_subscriptions.clear();
        m_tickerToGenerations.clear();
        m_aliasToTicker.clear();
        m_depthBooks.clear();
        m_primaryGeneration.store(0);
    }
    {
        std::lock_guard lock(m_historyMutex);
        for (const auto& job : m_historyQueue) {
            std::lock_guard stateLock(m_mutex);
            m_cancelledGenerations.insert(job.request.generation);
        }
        m_historyQueue.clear();
    }
    {
        std::lock_guard lock(m_restMutex);
        m_restQueue.clear();
    }
}

void FyersAdapter::shutdown() noexcept {
    if (m_shutdown.exchange(true)) return;
    m_acceptingCallbacks.store(false);
    setDataCallbacks({});
    // Wake any idle-socket task currently waiting on its five-second reuse
    // grace period so shutdown does not have to join a sleeping worker.
    m_restCv.notify_all();

    stopWebSocket();

    {
        std::lock_guard lock(m_mutex);
        for (auto& [generation, sub] : m_subscriptions) {
            m_cancelledGenerations.insert(generation);
            if (sub) {
                sub->active.store(false);
                std::lock_guard callbackLock(sub->callbackMutex);
                sub->callback = {};
            }
        }
        m_subscriptions.clear();
        m_tickerToGenerations.clear();
        m_aliasToTicker.clear();
        m_depthBooks.clear();
        m_primaryGeneration.store(0);
    }

    {
        std::lock_guard lock(m_historyMutex);
        m_historyStop = true;
        m_historyQueue.clear();
    }
    m_historyCv.notify_all();

    {
        std::lock_guard lock(m_restMutex);
        m_restStop = true;
        m_restQueue.clear();
    }
    m_restCv.notify_all();

    if (m_historyThread.joinable()) m_historyThread.join();
    for (auto& thread : m_restThreads) {
        if (thread.joinable()) thread.join();
    }
    m_restThreads.clear();

    std::lock_guard credLock(m_credMutex);
    common::wipeSecret(m_config.credentials.clientId);
    common::wipeSecret(m_config.credentials.secretKey);
    common::wipeSecret(m_config.credentials.accessToken);
    common::wipeSecret(m_config.credentials.refreshToken);
    common::wipeSecret(m_config.credentials.authCode);
}

// ---------------------------------------------------------------------------
// Credentials & authentication
// ---------------------------------------------------------------------------

void FyersAdapter::setCredentials(FyersCredentials credentials) {
    std::lock_guard lock(m_credMutex);
    m_config.credentials = std::move(credentials);
    fyers::FyersRest::Credentials restCreds;
    restCreds.clientId = m_config.credentials.clientId;
    restCreds.secretKey = m_config.credentials.secretKey;
    restCreds.accessToken = m_config.credentials.accessToken;
    restCreds.refreshToken = m_config.credentials.refreshToken;
    m_rest.setCredentials(std::move(restCreds));
}

FyersCredentials FyersAdapter::credentials() const {
    std::lock_guard lock(m_credMutex);
    return m_config.credentials;
}

std::string FyersAdapter::lastCredentialError() const {
    std::lock_guard lock(m_credMutex);
    return m_lastCredentialError;
}

bool FyersAdapter::loadCredentials(const std::string& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        std::lock_guard lock(m_credMutex);
        m_lastCredentialError = "Could not open Fyers credentials file: " + path;
        return false;
    }
    std::string content((std::istreambuf_iterator<char>(input)),
                        std::istreambuf_iterator<char>());
    return loadCredentialsFromJson(content);
}

bool FyersAdapter::loadCredentialsFromJson(std::string_view json) {
    try {
        const auto document = nlohmann::json::parse(json.begin(), json.end());
        if (!document.is_object()) {
            std::lock_guard lock(m_credMutex);
            m_lastCredentialError = "Fyers credentials must be a JSON object.";
            return false;
        }

        FyersCredentials creds;
        creds.clientId = firstNonEmpty(document, "client_id", "clientId");
        creds.secretKey = firstNonEmpty(document, "secret_key", "secretKey");
        creds.accessToken = firstNonEmpty(document, "access_token", "accessToken");
        creds.refreshToken = firstNonEmpty(document, "refresh_token", "refreshToken");
        creds.authCode = firstNonEmpty(document, "auth_code", "authCode");
        creds.redirectUri = firstNonEmpty(document, "redirect_uri", "redirectUri");

        if (creds.clientId.empty()) {
            std::lock_guard lock(m_credMutex);
            m_lastCredentialError = "Fyers client_id (App ID) is required.";
            return false;
        }
        if (creds.accessToken.empty() && creds.authCode.empty() && creds.refreshToken.empty()) {
            std::lock_guard lock(m_credMutex);
            m_lastCredentialError =
                "Provide access_token, auth_code, or refresh_token for Fyers.";
            return false;
        }
        if ((!creds.authCode.empty() || creds.accessToken.empty()) &&
            creds.secretKey.empty() && creds.accessToken.empty()) {
            std::lock_guard lock(m_credMutex);
            m_lastCredentialError =
                "Fyers secret_key is required when exchanging auth_code or refresh_token.";
            return false;
        }

        if (const std::string api = firstNonEmpty(document, "api_base_url", "apiBaseUrl");
            !api.empty()) {
            m_config.apiBaseUrl = api;
        }
        if (const std::string data = firstNonEmpty(document, "data_base_url", "dataBaseUrl");
            !data.empty()) {
            m_config.dataBaseUrl = data;
        }
        if (const std::string tbt = firstNonEmpty(document, "tbt_url", "tbtUrl");
            !tbt.empty()) {
            m_config.tbtUrl = tbt;
        }
        if (const std::string tbtWs = firstNonEmpty(document, "tbt_socket_url", "tbtSocketUrl");
            !tbtWs.empty()) {
            m_config.tbtSocketUrl = tbtWs;
        }
        if (const std::string cmUrl = firstNonEmpty(document, "cm_master_url", "cmMasterUrl");
            !cmUrl.empty()) {
            m_config.cmMasterUrl = cmUrl;
        }
        if (const std::string foUrl = firstNonEmpty(document, "fo_master_url", "foMasterUrl");
            !foUrl.empty()) {
            m_config.foMasterUrl = foUrl;
        }
        if (const std::string mcxUrl = firstNonEmpty(document, "mcx_master_url", "mcxMasterUrl");
            !mcxUrl.empty()) {
            m_config.mcxMasterUrl = mcxUrl;
        }
        if (const std::string exch = firstNonEmpty(document, "default_exchange", "defaultExchange");
            !exch.empty()) {
            m_config.defaultExchange = upperAscii(exch);
        }
        if (const auto maxSyms = common::optionalInteger(document, "max_tbt_symbols");
            maxSyms && *maxSyms > 0) {
            m_config.maxTbtSymbols = static_cast<std::size_t>(*maxSyms);
        }

        fyers::FyersRest::Endpoints endpoints;
        endpoints.apiBaseUrl = m_config.apiBaseUrl;
        endpoints.dataBaseUrl = m_config.dataBaseUrl;
        endpoints.tbtUrl = m_config.tbtUrl;
        endpoints.cmMasterUrl = m_config.cmMasterUrl;
        endpoints.foMasterUrl = m_config.foMasterUrl;
        endpoints.mcxMasterUrl = m_config.mcxMasterUrl;
        m_rest.setEndpoints(std::move(endpoints));

        setCredentials(std::move(creds));
        {
            std::lock_guard lock(m_credMutex);
            m_lastCredentialError.clear();
        }
        return true;
    } catch (const std::exception& exception) {
        std::lock_guard lock(m_credMutex);
        m_lastCredentialError = std::string("Invalid Fyers credentials JSON: ") + exception.what();
        return false;
    }
}

bool FyersAdapter::connect() {
    if (m_shutdown.load()) return false;
    FyersCredentials creds = credentials();
    if (creds.clientId.empty()) {
        std::lock_guard lock(m_credMutex);
        m_lastCredentialError = "Fyers client_id is not configured.";
        return false;
    }

    if (!creds.accessToken.empty()) {
        std::lock_guard lock(m_credMutex);
        m_lastCredentialError.clear();
        vc::log::info("Fyers session ready for client %s (access token configured)",
                      maskClientId(creds.clientId).c_str());
        return true;
    }

    std::string error;
    if (!creds.authCode.empty()) {
        if (m_rest.exchangeAuthCode(
                creds.authCode, [this] { return m_shutdown.load(); }, &error)) {
            const auto updated = m_rest.credentials();
            std::lock_guard lock(m_credMutex);
            m_config.credentials.accessToken = updated.accessToken;
            m_config.credentials.refreshToken = updated.refreshToken;
            common::wipeSecret(m_config.credentials.authCode);
            m_lastCredentialError.clear();
            vc::log::info("Fyers auth_code exchanged for client %s",
                          maskClientId(creds.clientId).c_str());
            return true;
        }
        std::lock_guard lock(m_credMutex);
        m_lastCredentialError = error.empty() ? "Fyers auth_code exchange failed." : error;
        return false;
    }

    if (!creds.refreshToken.empty()) {
        return refreshAccessToken();
    }

    std::lock_guard lock(m_credMutex);
    m_lastCredentialError = "No Fyers access_token, auth_code, or refresh_token provided.";
    return false;
}

bool FyersAdapter::refreshAccessToken() {
    std::string error;
    if (m_rest.refreshAccessToken([this] { return m_shutdown.load(); }, &error)) {
        const auto updated = m_rest.credentials();
        std::lock_guard lock(m_credMutex);
        m_config.credentials.accessToken = updated.accessToken;
        m_config.credentials.refreshToken = updated.refreshToken;
        m_lastCredentialError.clear();
        return true;
    }
    std::lock_guard lock(m_credMutex);
    m_lastCredentialError = error.empty() ? "Fyers token refresh failed." : error;
    return false;
}

bool FyersAdapter::connectWithCredentials(std::string_view json, std::string& error) {
    if (!loadCredentialsFromJson(json)) {
        error = lastCredentialError();
        return false;
    }
    if (!connect()) {
        error = lastCredentialError();
        return false;
    }
    error.clear();
    return true;
}

// ---------------------------------------------------------------------------
// Subscriptions & WebSocket
// ---------------------------------------------------------------------------

std::size_t FyersAdapter::availableLiveSubscriptionSlots() const noexcept {
    std::lock_guard lock(m_mutex);
    const std::size_t maxSlots = maxLiveSubscriptions();
    const std::size_t used = m_tickerToGenerations.size();
    return used >= maxSlots ? 0 : (maxSlots - used);
}

bool FyersAdapter::hasActiveSubscriptions() const {
    std::lock_guard lock(m_mutex);
    return !m_subscriptions.empty();
}

void FyersAdapter::promotePrimaryLocked() {
    std::uint64_t latest = 0;
    for (const auto& [generation, sub] : m_subscriptions) {
        if (sub && sub->active.load() && generation > latest) latest = generation;
    }
    m_primaryGeneration.store(latest);
}

void FyersAdapter::subscribeLive(const std::string& symbol, std::uint64_t generation,
                                 LiveCallback callback) {
    vc::Instrument instrument;
    instrument.symbol = symbol;
    instrument.exchange = m_config.defaultExchange;
    subscribeInternal(instrument, generation, std::move(callback));
}

void FyersAdapter::subscribeLive(const vc::Instrument& instrument, std::uint64_t generation,
                                 LiveCallback callback) {
    subscribeInternal(instrument, generation, std::move(callback));
}

void FyersAdapter::subscribeInternal(const vc::Instrument& instrument,
                                     std::uint64_t generation,
                                     LiveCallback callback) {
    if (m_shutdown.load() || !callback) return;

    const std::string exchange = instrument.exchange.empty()
        ? m_config.defaultExchange
        : instrument.exchange;
    const std::string ticker = fyers::fyersTicker(instrument.symbol, exchange);
    if (ticker.empty()) return;

    auto sub = std::make_shared<Subscription>();
    sub->generation = generation;
    sub->instrument = instrument;
    if (sub->instrument.exchange.empty()) sub->instrument.exchange = exchange;
    sub->ticker = ticker;
    sub->alias = instrument.id;
    sub->callback = std::move(callback);
    sub->option = optionMetaFor(sub->instrument);

    bool needWireSubscribe = false;
    {
        std::lock_guard lock(m_mutex);
        m_cancelledGenerations.erase(generation);
        m_subscriptions[generation] = sub;
        auto& gens = m_tickerToGenerations[ticker];
        needWireSubscribe = gens.empty();
        gens.insert(generation);
        if (!sub->alias.empty()) m_aliasToTicker[sub->alias] = ticker;
        if (m_depthBooks.find(ticker) == m_depthBooks.end()) {
            auto book = std::make_shared<common::DepthBook>();
            book->reserve(fyers::kMaxDepthLevels, fyers::kMaxDepthLevels);
            m_depthBooks.emplace(ticker, std::move(book));
        }
        promotePrimaryLocked();
    }

    const bool dataSocketWasRunning = m_dataWsStarted.load();
    ensureWebSocket();
    ensureDataWebSocket();
    if (needWireSubscribe) {
        sendSubscription(ticker, true);
        if (dataSocketWasRunning && m_dataWsStarted.load()) subscribeDataSymbols();
    }
}

void FyersAdapter::unsubscribe(std::uint64_t generation) noexcept {
    removeLiveSubscription(generation);
}

void FyersAdapter::removeLiveSubscription(std::uint64_t generation) noexcept {
    std::string tickerToUnsubscribe;
    bool emptyAfterRemove = false;
    {
        std::lock_guard lock(m_mutex);
        m_cancelledGenerations.insert(generation);
        const auto it = m_subscriptions.find(generation);
        if (it == m_subscriptions.end()) return;
        const std::string ticker = it->second ? it->second->ticker : std::string{};
        if (it->second) {
            it->second->active.store(false);
            std::lock_guard callbackLock(it->second->callbackMutex);
            it->second->callback = {};
        }
        m_subscriptions.erase(it);

        if (!ticker.empty()) {
            auto tickerIt = m_tickerToGenerations.find(ticker);
            if (tickerIt != m_tickerToGenerations.end()) {
                tickerIt->second.erase(generation);
                if (tickerIt->second.empty()) {
                    m_tickerToGenerations.erase(tickerIt);
                    m_depthBooks.erase(ticker);
                    tickerToUnsubscribe = ticker;
                }
            }
        }
        promotePrimaryLocked();
        emptyAfterRemove = m_subscriptions.empty();
    }

    if (!tickerToUnsubscribe.empty() && m_wsStarted.load()) sendSubscription(tickerToUnsubscribe, false);
    if (emptyAfterRemove) {
        // Subscription changes come from the dashboard thread. Joining the
        // socket workers here can block UI teardown, so stop only from a
        // worker and only if a new chart has not subscribed in the meantime.
        runRestTask([this] {
            // The dashboard unsubscribes immediately before opening the chart.
            // Give the chart a short window to attach its subscriptions so the
            // Fyers TLS socket is reused instead of torn down and recreated.
            {
                std::unique_lock lock(m_restMutex);
                if (m_restCv.wait_for(lock, std::chrono::seconds(5), [this] {
                        return m_restStop || m_shutdown.load();
                    })) {
                    return;
                }
            }
            stopWebSocketIfIdle();
        });
    } else if (!tickerToUnsubscribe.empty()) {
        if (m_dataWsStarted.load()) {
            {
                std::lock_guard apiLock(m_dataWsApiMutex);
                if (m_dataWs && m_dataWsReady.load()) {
                    const char* symbol = tickerToUnsubscribe.c_str();
                    (void)fyers_data_ws_unsubscribe(m_dataWs, &symbol, 1,
                                                    FYERS_DATA_TYPE_SYMBOL_UPDATE, 11);
                }
            }
            subscribeDataSymbols();
        }
    }
}

std::vector<std::string> FyersAdapter::buildSubscribePayloads() const {
    std::vector<std::string> payloads;
    std::lock_guard lock(m_mutex);
    payloads.reserve(m_tickerToGenerations.size() + 1);
    for (const auto& [ticker, gens] : m_tickerToGenerations) {
        if (!gens.empty()) {
            payloads.push_back(fyers::subscribeMessage(ticker, "1", true, "depth"));
        }
    }
    if (!payloads.empty()) {
        constexpr std::string_view kDepthChannel = "1";
        payloads.push_back(fyers::resumeChannelsMessage(
            std::span<const std::string_view>(&kDepthChannel, 1)));
    }
    return payloads;
}

void FyersAdapter::ensureWebSocket() {
    if (m_shutdown.load()) return;
    std::lock_guard lock(m_wsMutex);
    if (m_wsStarted.load()) return;

    std::string socketUrl = m_config.tbtSocketUrl;
    if (socketUrl.empty()) {
        std::string resolveError;
        socketUrl = m_rest.resolveTbtSocketUrl(
            [this] { return m_shutdown.load(); }, &resolveError);
        if (socketUrl.empty()) {
            if (!resolveError.empty()) {
                vc::log::warn("Fyers TBT URL lookup failed (%s); falling back to %s",
                              resolveError.c_str(), m_config.tbtFallbackUrl.c_str());
            }
            socketUrl = m_config.tbtFallbackUrl;
        }
    }
    m_resolvedTbtUrl = socketUrl;

    fyers::FyersWebSocket::Options options;
    options.url = socketUrl;
    const std::string auth = m_rest.authorizationHeader();
    if (!auth.empty()) options.headers = {{"Authorization", auth}};
    options.heartbeatSeconds = m_config.heartbeatSeconds;
    options.heartbeatMessage = "ping";
    options.heartbeatReply = "pong";
    options.connectTimeoutSeconds = m_config.webSocketConnectTimeoutSeconds;
    options.reconnectInitialMs = m_config.reconnectInitialMs;
    options.reconnectMaxMs = m_config.reconnectMaxMs;
    options.tlsVerifyPeer = m_config.webSocketTlsVerifyPeer;
    options.tlsCaPath = m_config.webSocketTlsCaPath;
    options.resubscribe = [this] { return buildSubscribePayloads(); };

    fyers::FyersWebSocket::Callbacks callbacks;
    callbacks.onBinary = [this](std::span<const std::byte> data) { onWsBinary(data); };
    callbacks.onText = [this](std::string_view text) { onWsText(text); };
    callbacks.onError = [](std::string_view message) {
        vc::log::warn("Fyers WebSocket error: %.*s",
                      static_cast<int>(message.size()), message.data());
    };
    callbacks.onClose = [] {};

    m_ws.setOptions(std::move(options));
    m_ws.setCallbacks(std::move(callbacks));
    if (m_ws.start()) {
        m_wsStarted.store(true);
    }
}

void FyersAdapter::sendSubscription(const std::string& ticker, bool subscribe) {
    if (!m_wsStarted.load() || ticker.empty() ||
        m_ws.state() != common::ConnectionState::Connected) return;
    m_ws.send(fyers::subscribeMessage(ticker, "1", subscribe, "depth"));
    if (subscribe) {
        constexpr std::string_view kDepthChannel = "1";
        m_ws.send(fyers::resumeChannelsMessage(
            std::span<const std::string_view>(&kDepthChannel, 1)));
    }
}

void FyersAdapter::stopWebSocket() {
    {
        std::lock_guard lock(m_wsMutex);
        if (m_wsStarted.exchange(false)) m_ws.stop();
    }
    stopDataWebSocket();
}

void FyersAdapter::stopWebSocketIfIdle() {
    std::lock_guard socketLock(m_wsMutex);
    {
        std::lock_guard subscriptionLock(m_mutex);
        if (!m_subscriptions.empty()) return;
    }
    if (m_wsStarted.exchange(false)) m_ws.stop();
    stopDataWebSocket();
}

void FyersAdapter::ensureDataWebSocket() {
    if (m_shutdown.load()) return;
    std::lock_guard lock(m_dataWsMutex);
    if (m_dataWsStarted.load()) return;
    m_dataWsReady.store(false);
    std::call_once(g_fyersSdkInit, [] { (void)fyers_init(); });

    std::string accessToken = m_config.credentials.accessToken;
    if (accessToken.find(':') == std::string::npos && !m_config.credentials.clientId.empty()) {
        accessToken = m_config.credentials.clientId + ":" + accessToken;
    }
    // Let the adapter own reconnection. The SDK's internal reconnect worker
    // races its callbacks and connection teardown on Windows.
    m_dataWs = fyers_data_ws_create(accessToken.c_str(), false, nullptr, false, false,
                                    &FyersAdapter::dataWsMessage,
                                    &FyersAdapter::dataWsError,
                                    &FyersAdapter::dataWsConnect,
                                    &FyersAdapter::dataWsClose, 50);
    if (!m_dataWs) {
        vc::log::warn("Fyers Data WebSocket SDK could not create a session (check access token)");
        return;
    }
    {
        std::lock_guard registryLock(g_dataWsAdaptersMutex);
        g_dataWsAdapters[m_dataWs] = this;
    }
    m_dataWsStarted.store(true);
    const fyers_error_t result = fyers_data_ws_connect(m_dataWs);
    if (result != FYERS_OK) {
        if (result == FYERS_ERROR_NETWORK) {
            vc::log::warn("Fyers Data WebSocket SDK connection timed out; scheduling a fresh session");
            requestDataWebSocketRestart();
            return;
        }
        vc::log::warn("Fyers Data WebSocket SDK could not start (code %d)",
                      static_cast<int>(result));
        {
            std::lock_guard registryLock(g_dataWsAdaptersMutex);
            g_dataWsAdapters.erase(m_dataWs);
        }
        fyers_data_ws_destroy(m_dataWs);
        m_dataWs = nullptr;
        m_dataWsStarted.store(false);
        return;
    }
}

void FyersAdapter::stopDataWebSocket() {
    std::lock_guard lock(m_dataWsMutex);
    m_dataWsStarted.store(false);
    m_dataWsReady.store(false);
    if (!m_dataWs) return;
    fyers_data_ws_t* ws = m_dataWs;
    {
        std::lock_guard registryLock(g_dataWsAdaptersMutex);
        std::lock_guard callbackLock(m_dataWsCallbackMutex);
        std::lock_guard apiLock(m_dataWsApiMutex);
        g_dataWsAdapters.erase(ws);
        m_dataWs = nullptr;
    }
    // Never hold registry/callback/API locks while the SDK joins its worker
    // threads. A worker may be exiting through one of those callbacks.
    fyers_data_ws_close(ws);
    fyers_data_ws_destroy(ws);
}

void FyersAdapter::subscribeDataSymbols() {
    if (!m_dataWsReady.load()) return;
    std::vector<std::string> owned;
    {
        std::lock_guard lock(m_mutex);
        owned.reserve(m_tickerToGenerations.size());
        for (const auto& [ticker, generations] : m_tickerToGenerations) {
            if (!generations.empty()) owned.push_back(ticker);
        }
    }
    if (owned.empty()) return;
    std::vector<const char*> symbols;
    symbols.reserve(owned.size());
    for (const auto& symbol : owned) symbols.push_back(symbol.c_str());
    std::lock_guard apiLock(m_dataWsApiMutex);
    if (!m_dataWs || !m_dataWsStarted.load() || !m_dataWsReady.load()) return;
    const auto result = fyers_data_ws_subscribe(
        m_dataWs, symbols.data(), symbols.size(), FYERS_DATA_TYPE_SYMBOL_UPDATE, 11);
    if (result != FYERS_OK) {
        vc::log::warn("Fyers SymbolUpdate subscription failed (code %d)",
                      static_cast<int>(result));
    }
}

void FyersAdapter::requestDataWebSocketRestart() {
    if (m_shutdown.load() || m_dataWsRestartQueued.exchange(true)) return;
    runRestTask([this] { restartDataWebSocket(); });
}

void FyersAdapter::restartDataWebSocket() {
    stopDataWebSocket();
    std::this_thread::sleep_for(std::chrono::seconds(2));
    m_dataWsRestartQueued.store(false);
    if (!m_shutdown.load() && hasActiveSubscriptions()) ensureDataWebSocket();
}

void FyersAdapter::dataWsMessage(fyers_data_ws_t* ws, const char* message) {
    std::unique_lock registryLock(g_dataWsAdaptersMutex);
    const auto it = g_dataWsAdapters.find(ws);
    if (it == g_dataWsAdapters.end()) return;
    auto* adapter = it->second;
    std::unique_lock callbackLock(adapter->m_dataWsCallbackMutex);
    registryLock.unlock();
    if (message) adapter->onDataSocketText(message);
}

void FyersAdapter::dataWsError(fyers_data_ws_t* ws, const char* error) {
    vc::log::warn("Fyers Data WebSocket SDK error: %s", error ? error : "unknown error");
    std::unique_lock registryLock(g_dataWsAdaptersMutex);
    const auto it = g_dataWsAdapters.find(ws);
    if (it == g_dataWsAdapters.end()) return;
    auto* adapter = it->second;
    std::unique_lock callbackLock(adapter->m_dataWsCallbackMutex);
    registryLock.unlock();
    if (!error || std::strstr(error, "Connection to remote host was lost") ||
        std::strstr(error, "Connection error")) {
        adapter->requestDataWebSocketRestart();
    }
}

void FyersAdapter::dataWsConnect(fyers_data_ws_t* ws) {
    std::unique_lock registryLock(g_dataWsAdaptersMutex);
    const auto it = g_dataWsAdapters.find(ws);
    if (it == g_dataWsAdapters.end()) return;
    auto* adapter = it->second;
    std::unique_lock callbackLock(adapter->m_dataWsCallbackMutex);
    registryLock.unlock();
    adapter->m_dataWsReady.store(true);
    adapter->subscribeDataSymbols();
}

void FyersAdapter::dataWsClose(fyers_data_ws_t* ws, const char* reason) {
    vc::log::warn("Fyers Data WebSocket SDK closed: %s", reason ? reason : "unknown reason");
    std::unique_lock registryLock(g_dataWsAdaptersMutex);
    const auto it = g_dataWsAdapters.find(ws);
    if (it == g_dataWsAdapters.end()) return;
    auto* adapter = it->second;
    std::unique_lock callbackLock(adapter->m_dataWsCallbackMutex);
    registryLock.unlock();
    adapter->requestDataWebSocketRestart();
}

void FyersAdapter::onWsBinary(std::span<const std::byte> data) {
    if (m_shutdown.load() || !m_acceptingCallbacks.load()) return;
    fyers::SocketMessageInfo info;
    if (!fyers::decodeSocketMessage(data, &FyersAdapter::feedVisitor, this, info)) {
        vc::log::warn("Fyers: dropped malformed protobuf TBT frame (%zu bytes)", data.size());
        return;
    }
    if (info.error && !info.message.empty()) {
        vc::log::warn("Fyers TBT server error: %.*s",
                      static_cast<int>(info.message.size()), info.message.data());
    }
}

void FyersAdapter::onWsText(std::string_view text) {
    if (text == "pong" || text == "ping" || text.empty()) return;
    try {
        const auto document = nlohmann::json::parse(text.begin(), text.end());
        if (document.is_object() && common::boolean(document, "error", false)) {
            const std::string msg = common::text(document, "msg");
            if (!msg.empty()) vc::log::warn("Fyers TBT control error: %s", msg.c_str());
        }
    } catch (...) {
        // Ignore non-JSON control text.
    }
}

void FyersAdapter::onDataSocketText(std::string_view text) {
    if (m_shutdown.load() || !m_acceptingCallbacks.load() || text.empty() ||
        text == "ping" || text == "pong") return;
    handleSymbolUpdate(text);
}

void FyersAdapter::handleSymbolUpdate(std::string_view text) {
    try {
        const auto message = nlohmann::json::parse(text.begin(), text.end());
        if (!message.is_object()) return;
        const std::string type = common::text(message, "type");
        if (type != "sf" && type != "if") {
            if (common::text(message, "s") == "error") {
                const std::string reason = firstNonEmpty(message, "message", "msg");
                if (!reason.empty()) vc::log::warn("Fyers Data WebSocket: %s", reason.c_str());
            }
            return;
        }

        const std::string symbol = common::text(message, "symbol");
        const double ltp = common::number(message, "ltp", 0.0);
        if (symbol.empty() || !std::isfinite(ltp) || ltp <= 0.0) return;

        const std::string ticker = fyers::fyersTicker(symbol, m_config.defaultExchange);
        std::vector<std::shared_ptr<Subscription>> subscriptions;
        {
            std::lock_guard lock(m_mutex);
            const auto tickerIt = m_tickerToGenerations.find(ticker);
            if (tickerIt == m_tickerToGenerations.end()) return;
            subscriptions.reserve(tickerIt->second.size());
            for (const auto generation : tickerIt->second) {
                const auto it = m_subscriptions.find(generation);
                if (it != m_subscriptions.end() && it->second && it->second->active.load())
                    subscriptions.push_back(it->second);
            }
        }
        if (subscriptions.empty()) return;

        const auto exchangeTime = common::optionalInteger(message, "exch_feed_time");
        const auto lastTradeTime = common::optionalInteger(message, "last_traded_time");
        std::int64_t timestamp = exchangeTime && *exchangeTime > 0
            ? fyers::tbtTimeToNs(static_cast<std::uint64_t>(*exchangeTime))
            : (lastTradeTime && *lastTradeTime > 0
                ? fyers::tbtTimeToNs(static_cast<std::uint64_t>(*lastTradeTime)) : nowNs());
        if (timestamp <= 0) timestamp = nowNs();

        const auto cumulativeVolume = common::optionalInteger(message, "vol_traded_today");
        const auto lastQuantity = common::optionalInteger(message, "last_traded_qty");
        const double bid = common::number(message, "bid_price", 0.0);
        const double ask = common::number(message, "ask_price", 0.0);
        const double previousClose = common::number(message, "prev_close_price", 0.0);

        for (const auto& subscription : subscriptions) {
            vc::Tick tick;
            tick.timestamp = timestamp;
            tick.price = ltp;
            tick.bid = bid;
            tick.ask = ask;
            tick.previousClose = previousClose;
            if (type != "if") {
                if (cumulativeVolume) {
                    std::lock_guard volumeLock(subscription->dataVolumeMutex);
                    if (subscription->hasDataVolume &&
                        static_cast<std::uint64_t>(*cumulativeVolume) >= subscription->lastDataVolume) {
                        tick.quantity = static_cast<double>(
                            static_cast<std::uint64_t>(*cumulativeVolume) - subscription->lastDataVolume);
                    }
                    subscription->lastDataVolume = static_cast<std::uint64_t>(*cumulativeVolume);
                    subscription->hasDataVolume = true;
                } else if (lastQuantity && *lastQuantity > 0) {
                    tick.quantity = static_cast<double>(*lastQuantity);
                }
            }
            emitTick(subscription, tick);
        }
    } catch (const std::exception& exception) {
        vc::log::warn("Fyers Data WebSocket message parse failed: %s", exception.what());
    }
}

bool FyersAdapter::feedVisitor(void* context, const fyers::Feed& feed, bool snapshot) {
    auto* self = static_cast<FyersAdapter*>(context);
    if (!self || self->m_shutdown.load()) return false;
    self->handleFeed(feed, snapshot);
    return true;
}

void FyersAdapter::handleFeed(const fyers::Feed& feed, bool snapshot) {
    m_matchingSubscriptions.clear();
    m_matchingDepthBook.reset();

    bool isPrimary = false;
    {
        std::lock_guard lock(m_mutex);
        auto findByTicker = [&](std::string_view candidate) -> bool {
            if (candidate.empty()) return false;
            m_feedTickerScratch.assign(candidate.data(), candidate.size());
            auto tickerIt = m_tickerToGenerations.find(m_feedTickerScratch);
            if (tickerIt == m_tickerToGenerations.end()) {
                const auto aliasIt = m_aliasToTicker.find(m_feedTickerScratch);
                if (aliasIt == m_aliasToTicker.end()) return false;
                m_feedTickerScratch = aliasIt->second;
                tickerIt = m_tickerToGenerations.find(m_feedTickerScratch);
                if (tickerIt == m_tickerToGenerations.end()) return false;
            }
            const auto bookIt = m_depthBooks.find(m_feedTickerScratch);
            if (bookIt != m_depthBooks.end()) m_matchingDepthBook = bookIt->second;
            const std::uint64_t primary = m_primaryGeneration.load();
            for (const std::uint64_t generation : tickerIt->second) {
                const auto subIt = m_subscriptions.find(generation);
                if (subIt != m_subscriptions.end() && subIt->second && subIt->second->active.load()) {
                    m_matchingSubscriptions.push_back(subIt->second);
                    if (generation == primary) isPrimary = true;
                }
            }
            return !m_matchingSubscriptions.empty();
        };

        if (!findByTicker(feed.ticker)) {
            if (!findByTicker(feed.mapKey)) findByTicker(feed.token);
        }
    }

    if (m_matchingSubscriptions.empty()) return;

    const std::int64_t tsNs = feed.hasFeedTime
        ? fyers::tbtTimeToNs(feed.feedTime)
        : (feed.hasSendTime ? fyers::tbtTimeToNs(feed.sendTime) : nowNs());

    if (feed.hasDepth && !feed.depth.empty() && m_matchingDepthBook) {
        fyers::applyDepthUpdate(*m_matchingDepthBook, feed.depth, snapshot);
        if (isPrimary) {
            publishDepth(m_matchingDepthBook->levels(), tsNs);
        }
    }

    double bestBid = 0.0;
    double bestAsk = 0.0;
    if (m_matchingDepthBook) {
        const auto bids = m_matchingDepthBook->bids();
        const auto asks = m_matchingDepthBook->asks();
        if (!bids.empty()) bestBid = bids.front().price;
        if (!asks.empty()) bestAsk = asks.front().price;
    }

    // Publish option quote snapshot before any trade print so the host can
    // classify the trade against the same quote.
    for (const auto& sub : m_matchingSubscriptions) {
        if (!sub->option) continue;
        vc::OptionQuoteUpdate update;
        update.contract.underlying = sub->option->underlyingKey;
        update.contract.expiry = sub->option->expiryNs;
        update.contract.strikePrice = sub->option->strike;
        update.contract.right = sub->option->right;
        update.timestamp = tsNs;
        if (feed.hasQuote && feed.quote.hasLastTradedPrice) {
            update.ltp = fyers::paiseToRupees(feed.quote.lastTradedPricePaise);
        }
        if (feed.hasQuote && feed.quote.hasOpenInterest) {
            update.openInterest = static_cast<double>(feed.quote.openInterest);
        }
        if (bestBid > 0.0) update.bid = bestBid;
        if (bestAsk > 0.0) update.ask = bestAsk;
        publishOptionQuote(update);
        break; // one OptionQuoteUpdate per contract feed
    }

    if (feed.hasQuote && feed.quote.hasLastTradedPrice) {
        const double ltp = fyers::paiseToRupees(feed.quote.lastTradedPricePaise);
        const std::int64_t tradeTsNs = feed.quote.hasLastTradedTime && feed.quote.lastTradedTime > 0
            ? fyers::tbtTimeToNs(feed.quote.lastTradedTime)
            : tsNs;
        const std::uint32_t lastQty = feed.quote.hasLastTradedQuantity
            ? feed.quote.lastTradedQuantity : 0;
        const std::uint64_t volume = feed.quote.hasVolumeTradedToday
            ? feed.quote.volumeTradedToday : 0;

        vc::Tick tick;
        tick.timestamp = tradeTsNs;
        tick.price = ltp;
        tick.quantity = static_cast<double>(lastQty);
        tick.sequence = feed.sequence;
        if (bestBid > 0.0) tick.bid = bestBid;
        if (bestAsk > 0.0) tick.ask = bestAsk;
        if (feed.hasPreviousClose && feed.previousClosePaise > 0) {
            tick.previousClose = fyers::paiseToRupees(feed.previousClosePaise);
        }

        bool optionTradeChanged = false;
        std::shared_ptr<Subscription> optionSub;
        for (const auto& sub : m_matchingSubscriptions) {
            const bool changed = !sub->hasLastQuote ||
                sub->lastPrice != ltp ||
                sub->lastVolume != volume ||
                sub->lastQuantity != lastQty ||
                (feed.sequence > 0 && sub->lastSequence != feed.sequence) ||
                sub->lastTimestampNs != tradeTsNs;
            if (!changed) continue;
            sub->hasLastQuote = true;
            sub->lastPrice = ltp;
            sub->lastVolume = volume;
            sub->lastQuantity = lastQty;
            sub->lastSequence = feed.sequence;
            sub->lastTimestampNs = tradeTsNs;
            // Candle/live ticks come from the Data Socket SymbolUpdate stream;
            // TBT remains responsible for depth and option-flow information.
            if (sub->option && !optionSub) {
                optionTradeChanged = true;
                optionSub = sub;
            }
        }

        if (optionTradeChanged && optionSub && optionSub->option && tick.quantity > 0.0) {
            const double multiplier = optionSub->option->multiplier > 0.0
                ? optionSub->option->multiplier : 1.0;
            vc::OptionFlowTrade trade;
            trade.timestamp = tick.timestamp;
            trade.right = optionSub->option->right;
            trade.price = tick.price;
            trade.quantity = tick.quantity / multiplier;
            trade.multiplier = multiplier;
            if (bestBid > 0.0) trade.bid = bestBid;
            if (bestAsk > 0.0) trade.ask = bestAsk;
            trade.underlying = optionSub->option->underlyingCode;
            trade.underlyingKey = optionSub->option->underlyingKey;
            trade.contractId = optionSub->instrument.cacheKey();
            publishOptionTrade(trade);
        }
    }
}

void FyersAdapter::emitTick(const std::shared_ptr<Subscription>& subscription,
                            const vc::Tick& tick) {
    if (!subscription || !subscription->active.load() || !m_acceptingCallbacks.load()) return;
    if (cancelled(subscription->generation)) return;
    LiveCallback callback;
    {
        std::lock_guard callbackLock(subscription->callbackMutex);
        callback = subscription->callback;
    }
    if (callback) callback(subscription->generation, tick);
}

void FyersAdapter::publishDepth(std::span<const vc::MarketDepthLevel> levels, vc::TimestampNs timestamp) {
    if (!m_acceptingCallbacks.load() || m_shutdown.load()) return;
    publishMarketDepth(levels, timestamp);
}

// ---------------------------------------------------------------------------
// History
// ---------------------------------------------------------------------------

void FyersAdapter::requestHistory(const vc::MarketHistoryRequest& request,
                                  HistoryCallback callback) {
    if (m_shutdown.load() || !callback) return;
    {
        std::lock_guard lock(m_mutex);
        m_cancelledGenerations.erase(request.generation);
        ++m_pendingHistory[request.generation];
    }
    {
        std::lock_guard lock(m_historyMutex);
        if (m_historyStop) {
            finishHistory(request.generation);
            return;
        }
        m_historyQueue.push_back(HistoryJob{request, std::move(callback)});
    }
    m_historyCv.notify_one();
}

bool FyersAdapter::cancelled(std::uint64_t generation) const {
    std::lock_guard lock(m_mutex);
    if (m_cancelledGenerations.contains(generation)) return true;
    const auto it = m_subscriptions.find(generation);
    if (it != m_subscriptions.end() && it->second && !it->second->active.load()) return true;
    return false;
}

void FyersAdapter::finishHistory(std::uint64_t generation) noexcept {
    std::lock_guard lock(m_mutex);
    const auto it = m_pendingHistory.find(generation);
    if (it == m_pendingHistory.end()) return;
    if (it->second <= 1) m_pendingHistory.erase(it);
    else --it->second;
}

void FyersAdapter::historyWorker() {
    for (;;) {
        HistoryJob job;
        {
            std::unique_lock lock(m_historyMutex);
            m_historyCv.wait(lock, [this] {
                return m_historyStop || !m_historyQueue.empty();
            });
            if (m_historyStop && m_historyQueue.empty()) return;
            job = std::move(m_historyQueue.front());
            m_historyQueue.pop_front();
        }
        runHistory(std::move(job));
    }
}

bool FyersAdapter::throttleHistory(std::uint64_t generation) {
    return m_historyLimiter.acquire([this, generation] {
        return m_shutdown.load() || cancelled(generation);
    });
}

void FyersAdapter::runHistory(HistoryJob job) {
    HistoryFinish finish{*this, job.request.generation};
    const std::uint64_t generation = job.request.generation;
    auto deliver = [&](vc::MarketHistory history) {
        if (m_shutdown.load() || cancelled(generation) || !m_acceptingCallbacks.load()) return;
        if (job.callback) job.callback(generation, std::move(history));
    };

    if (m_shutdown.load() || cancelled(generation) || !job.callback) return;

    const std::int64_t tfSeconds = job.request.timeframe.secondsCount();
    const auto choice = fyers::chooseResolution(tfSeconds);
    if (!choice) {
        vc::MarketHistory empty;
        empty.success = false;
        deliver(std::move(empty));
        return;
    }

    const std::string exchange = job.request.instrument.exchange.empty()
        ? m_config.defaultExchange
        : job.request.instrument.exchange;
    const std::string symbol = !job.request.instrument.symbol.empty()
        ? job.request.instrument.symbol
        : job.request.symbol;
    const std::string ticker = fyers::fyersTicker(symbol, exchange);

    const std::int64_t toNs = nowNs();
    std::int64_t fromNs = 0;
    // Fyers Standard plan history is limited to one year for intraday data
    // and five years for daily and higher intervals. Clamp before chunking:
    // chunking alone still sends the oldest chunk outside the plan window.
    const std::int64_t planHistoryDays = choice->resolution.intraday ? 365 : 1825;
    const std::int64_t planEarliestNs = toNs - planHistoryDays * kSecondsPerDay * kNsPerSecond;
    if (job.request.afterTime) {
        fromNs = std::max(*job.request.afterTime, planEarliestNs);
    } else {
        const std::int64_t maxDays = m_config.historyMaxDaysDefault > 0
            ? std::min<std::int64_t>(m_config.historyMaxDaysDefault,
                                     choice->resolution.maxDaysPerRequest)
            : static_cast<std::int64_t>(choice->resolution.maxDaysPerRequest);
        fromNs = toNs - maxDays * kSecondsPerDay * kNsPerSecond;
    }
    if (fromNs > toNs) fromNs = toNs;

    if (ticker.empty()) {
        vc::MarketHistory empty;
        empty.success = false;
        deliver(std::move(empty));
        return;
    }

    std::vector<vc::Candle> raw;
    if (!fetchCandlesChunked(job.request, ticker, choice->resolution, fromNs, toNs,
                             generation, raw)) {
        vc::MarketHistory failure;
        failure.success = false;
        deliver(std::move(failure));
        return;
    }

    common::sortAndDedupeCandles(raw);
    if (!choice->native) {
        common::rebucketCandles(raw, std::max<std::int64_t>(1, tfSeconds) * kNsPerSecond);
    }
    if (job.request.afterTime) {
        common::filterCandlesFrom(raw, std::max(*job.request.afterTime, fromNs));
    }

    vc::MarketHistory result;
    result.candles = std::move(raw);
    result.success = true;
    deliver(std::move(result));
}

bool FyersAdapter::fetchCandlesChunked(const vc::MarketHistoryRequest& request,
                                       const std::string& ticker,
                                       const fyers::Resolution& resolution,
                                       std::int64_t fromNs, std::int64_t toNs,
                                       std::uint64_t generation,
                                       std::vector<vc::Candle>& out) {
    (void)request;
    const int maxDays = m_config.historyMaxDaysDefault > 0
        ? std::min(m_config.historyMaxDaysDefault, resolution.maxDaysPerRequest)
        : resolution.maxDaysPerRequest;
    const std::int64_t chunkNs =
        std::max<std::int64_t>(1, maxDays) * kSecondsPerDay * kNsPerSecond;

    common::HistoryChunker chunker(fromNs, toNs, chunkNs);
    common::TimeRange range;
    while (chunker.next(range)) {
        if (m_shutdown.load() || cancelled(generation)) return false;
        const std::int64_t fromSec = std::max<std::int64_t>(0, range.beginNs / kNsPerSecond);
        const std::int64_t toSec = std::max<std::int64_t>(fromSec, range.endNs / kNsPerSecond);

        bool ok = false;
        std::string error;
        for (int attempt = 0; attempt < 2; ++attempt) {
            if (!throttleHistory(generation)) return false;
            std::vector<vc::Candle> chunk;
            ok = m_rest.history(
                ticker, resolution.name, fromSec, toSec,
                /*continuous=*/false, /*openInterest=*/false, chunk,
                [this, generation] { return m_shutdown.load() || cancelled(generation); },
                &error);
            if (ok) {
                out.insert(out.end(),
                           std::make_move_iterator(chunk.begin()),
                           std::make_move_iterator(chunk.end()));
                break;
            }
            if (m_shutdown.load() || cancelled(generation)) return false;
            m_historyLimiter.deferFor(std::chrono::milliseconds(2000));
            if (attempt == 0) {
                vc::log::warn("Fyers history chunk retry (%s %s): %s",
                              ticker.c_str(), resolution.name, error.c_str());
            }
        }
        if (!ok) {
            vc::log::warn("Fyers history chunk failed (%s %s): %s",
                          ticker.c_str(), resolution.name, error.c_str());
            return false;
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// REST worker & quotes
// ---------------------------------------------------------------------------

void FyersAdapter::restWorker() {
    for (;;) {
        std::function<void()> task;
        {
            std::unique_lock lock(m_restMutex);
            m_restCv.wait(lock, [this] { return m_restStop || !m_restQueue.empty(); });
            if (m_restStop && m_restQueue.empty()) return;
            task = std::move(m_restQueue.front());
            m_restQueue.pop_front();
        }
        if (task) task();
    }
}

void FyersAdapter::runRestTask(std::function<void()> task) {
    if (m_shutdown.load() || !task) return;
    {
        std::lock_guard lock(m_restMutex);
        if (m_restStop) return;
        m_restQueue.push_back(std::move(task));
    }
    m_restCv.notify_one();
}

void FyersAdapter::requestRestLiveQuotes(std::vector<vc::Instrument> instruments,
                                         RestLiveQuotesCallback callback) {
    if (!callback) return;
    if (m_shutdown.load() || instruments.empty()) {
        callback({});
        return;
    }

    runRestTask([this, instruments = std::move(instruments), callback = std::move(callback)]() mutable {
        std::vector<RestLiveQuote> results;
        const std::size_t batchSize = std::max<std::size_t>(1, restLiveQuoteBatchSize());

        for (std::size_t offset = 0; offset < instruments.size(); offset += batchSize) {
            if (m_shutdown.load()) break;
            if (!m_restQuoteLimiter.acquire([this] { return m_restStop || m_shutdown.load(); })) {
                break;
            }
            const std::size_t end = std::min(instruments.size(), offset + batchSize);
            std::vector<std::string> tickers;
            std::unordered_map<std::string, vc::Instrument> byTicker;
            tickers.reserve(end - offset);
            for (std::size_t i = offset; i < end; ++i) {
                const auto& inst = instruments[i];
                const std::string exch = inst.exchange.empty()
                    ? m_config.defaultExchange : inst.exchange;
                const std::string ticker = fyers::fyersTicker(inst.symbol, exch);
                if (!ticker.empty() && byTicker.emplace(ticker, inst).second) {
                    tickers.push_back(ticker);
                }
            }
            if (tickers.empty()) continue;

            std::vector<fyers::FyersRest::RestQuote> quotes;
            std::string error;
            if (!m_rest.quotes(
                    tickers, quotes,
                    [this] { return m_restStop || m_shutdown.load(); }, &error)) {
                vc::log::warn("Fyers REST quotes failed: %s", error.c_str());
                continue;
            }

            const std::int64_t tsNs = nowNs();
            for (const auto& q : quotes) {
                const auto instIt = byTicker.find(q.symbol);
                if (instIt == byTicker.end()) continue;
                RestLiveQuote item;
                item.instrument = instIt->second;
                item.tick.timestamp = tsNs;
                item.tick.price = q.ltp;
                item.tick.previousClose = q.previousClose;
                item.tick.bid = q.bid;
                item.tick.ask = q.ask;
                results.push_back(std::move(item));
            }
        }

        if (m_acceptingCallbacks.load() && !m_shutdown.load()) {
            callback(std::move(results));
        }
    });
}

// ---------------------------------------------------------------------------
// Instrument catalog & options
// ---------------------------------------------------------------------------

std::size_t FyersAdapter::refreshInstrumentCatalog() {
    return downloadInstrumentCatalog();
}

std::vector<vc::Instrument> FyersAdapter::instruments() const {
    std::lock_guard lock(m_mutex);
    std::vector<vc::Instrument> out;
    out.reserve(m_catalog.size());
    for (const auto& record : m_catalog) {
        out.push_back(record.instrument);
    }
    return out;
}

std::vector<vc::Instrument> FyersAdapter::chartInstruments() {
    {
        std::lock_guard lock(m_mutex);
        if (!m_catalog.empty()) {
            std::vector<vc::Instrument> out;
            out.reserve(m_catalog.size());
            for (const auto& record : m_catalog) {
                if (!record.isOption) out.push_back(record.instrument);
            }
            return out;
        }
    }
    downloadInstrumentCatalog();
    std::lock_guard lock(m_mutex);
    std::vector<vc::Instrument> out;
    out.reserve(m_catalog.size());
    for (const auto& record : m_catalog) {
        if (!record.isOption) out.push_back(record.instrument);
    }
    return out;
}

std::optional<vc::Instrument> FyersAdapter::lookupInstrument(const std::string& exchange,
                                                             const std::string& symbol) {
    const std::string target = fyers::fyersTicker(symbol, exchange);
    std::lock_guard lock(m_mutex);
    for (const auto& record : m_catalog) {
        if (record.instrument.symbol == target) return record.instrument;
    }
    return std::nullopt;
}

std::size_t FyersAdapter::downloadInstrumentCatalog() {
    {
        std::unique_lock lock(m_catalogLoadMutex);
        if (m_catalogLoading) {
            m_catalogLoadCv.wait(lock, [this] { return !m_catalogLoading || m_shutdown.load(); });
            std::lock_guard dataLock(m_mutex);
            return m_catalogRecords;
        }
        if (m_catalogAttempted) {
            std::lock_guard dataLock(m_mutex);
            if (!m_catalog.empty()) return m_catalogRecords;
        }
        m_catalogLoading = true;
    }

    auto loadSegment = [&](std::string_view cacheKey, std::string_view url) -> std::string {
        if (auto cached = BrokerInstrumentMasterCache::loadFresh(cacheKey)) {
            return *cached;
        }
        const auto response = m_rest.downloadSymbolMaster(
            url, [this] { return m_shutdown.load(); }, m_config.masterTimeoutSeconds);
        if (response.ok() && !response.body.empty()) {
            (void)BrokerInstrumentMasterCache::store(cacheKey, response.body);
            return response.body;
        }
        if (auto stale = BrokerInstrumentMasterCache::loadMostRecent(cacheKey)) {
            return *stale;
        }
        return {};
    };

    const std::string cmCsv = loadSegment(kCmCacheKey, m_config.cmMasterUrl);
    const std::string foCsv = loadSegment(kFoCacheKey, m_config.foMasterUrl);
    const std::string mcxCsv = loadSegment(kMcxCacheKey, m_config.mcxMasterUrl);

    std::vector<fyers::SymbolRecord> parsed;
    if (!cmCsv.empty()) (void)fyers::parseSymbolMasterCsv(cmCsv, /*foSegment=*/false, parsed);
    if (!foCsv.empty()) (void)fyers::parseSymbolMasterCsv(foCsv, /*foSegment=*/true, parsed);
    if (!mcxCsv.empty()) (void)fyers::parseSymbolMasterCsv(mcxCsv, /*foSegment=*/true, parsed, "MCX");

    std::size_t count = 0;
    {
        std::lock_guard lock(m_mutex);
        m_catalog = std::move(parsed);
        m_catalogRecords = m_catalog.size();
        count = m_catalogRecords;
        rebuildCatalogIndexes();
    }

    {
        std::lock_guard lock(m_catalogLoadMutex);
        m_catalogLoading = false;
        m_catalogAttempted = true;
    }
    m_catalogLoadCv.notify_all();
    vc::log::info("Fyers instrument catalog loaded: %zu records", count);
    return count;
}

void FyersAdapter::rebuildCatalogIndexes() {
    m_optionMetaByTicker.clear();
    m_underlyingByCode.clear();
    for (const auto& record : m_catalog) {
        if (!record.isOption && !record.isFuture && !record.underlyingCode.empty()) {
            m_underlyingByCode.try_emplace(record.underlyingCode, record.instrument);
        }
    }
    for (const auto& record : m_catalog) {
        if (!record.isOption) continue;
        auto meta = std::make_shared<OptionMeta>();
        meta->underlyingCode = record.underlyingCode;
        const auto underIt = m_underlyingByCode.find(record.underlyingCode);
        meta->underlyingKey = underIt != m_underlyingByCode.end()
            ? underIt->second.cacheKey()
            : record.underlyingCode;
        meta->expiryNs = record.expiryNs;
        meta->strike = record.strike;
        meta->right = record.right;
        meta->multiplier = record.instrument.contractMultiplier;
        m_optionMetaByTicker[record.instrument.symbol] = std::move(meta);
    }
}

std::shared_ptr<const FyersAdapter::OptionMeta> FyersAdapter::optionMetaFor(
    const vc::Instrument& instrument) const {
    const std::string exch = instrument.exchange.empty()
        ? m_config.defaultExchange : instrument.exchange;
    const std::string ticker = fyers::fyersTicker(instrument.symbol, exch);
    std::lock_guard lock(m_mutex);
    const auto it = m_optionMetaByTicker.find(ticker);
    return it != m_optionMetaByTicker.end() ? it->second : nullptr;
}

void FyersAdapter::requestOptionInstruments(const std::vector<vc::Instrument>& underlyings,
                                            OptionInstrumentsCallback callback) {
    if (!callback) return;
    if (m_shutdown.load() || underlyings.empty()) {
        callback({});
        return;
    }

    runRestTask([this, underlyings, callback = std::move(callback)]() mutable {
        {
            std::lock_guard lock(m_mutex);
            if (m_catalog.empty()) {
                // Unlock before downloading.
            }
        }
        downloadInstrumentCatalog();

        std::unordered_map<std::string, vc::Instrument> wanted;
        for (const auto& underlying : underlyings) {
            const std::string code = fyers::underlyingCode(underlying.symbol);
            if (!code.empty()) wanted.try_emplace(code, underlying);
        }

        std::vector<OptionInstrument> out;
        {
            std::lock_guard lock(m_mutex);
            for (const auto& record : m_catalog) {
                if (!record.isOption) continue;
                const auto it = wanted.find(record.underlyingCode);
                if (it == wanted.end()) continue;
                OptionInstrument opt;
                opt.instrument = record.instrument;
                opt.underlying = it->second;
                opt.expiry = record.expiryNs;
                opt.strike = record.strike;
                opt.right = record.right;
                opt.contractMultiplier = record.instrument.contractMultiplier;
                out.push_back(std::move(opt));
            }
        }

        if (m_acceptingCallbacks.load() && !m_shutdown.load()) {
            callback(std::move(out));
        }
    });
}

void FyersAdapter::requestOptionGreeks(const vc::Instrument& underlying,
                                         vc::TimestampNs expiry) {
    if (m_shutdown.load()) return;
    const std::string underlyingTicker = fyers::fyersUnderlyingTicker(underlying);
    if (underlyingTicker.empty()) return;
    const std::string underlyingKey = underlying.cacheKey();
    const std::int64_t expirySeconds = expiry > 0 ? expiry / kNsPerSecond : 0;

    runRestTask([this, underlyingTicker, underlyingKey, expiry, expirySeconds] {
        if (m_shutdown.load()) return;
        if (!m_optionChainLimiter.acquire([this] { return m_restStop || m_shutdown.load(); })) {
            return;
        }
        std::string dataJson;
        std::string error;
        if (!m_rest.optionChain(
                underlyingTicker, 25, expirySeconds, /*greeks=*/true, dataJson,
                [this] { return m_restStop || m_shutdown.load(); }, &error)) {
            vc::log::warn("Fyers option chain request failed (%s): %s",
                          underlyingTicker.c_str(), error.c_str());
            return;
        }

        try {
            const auto data = nlohmann::json::parse(dataJson);
            const auto chainIt = data.find("optionsChain");
            if (chainIt == data.end() || !chainIt->is_array()) return;

            const std::int64_t tsNs = nowNs();
            for (const auto& row : *chainIt) {
                if (!row.is_object()) continue;
                const auto strikeOpt = jsonOptDouble(row, "strike_price");
                if (!strikeOpt || *strikeOpt <= 0.0) continue;
                const std::string optionType = upperAscii(common::text(row, "option_type"));
                if (optionType != "CE" && optionType != "PE") continue;
                const auto nestedGreeksIt = row.find("greeks");
                const nlohmann::json* nestedGreeks =
                    nestedGreeksIt != row.end() && nestedGreeksIt->is_object()
                        ? &*nestedGreeksIt : nullptr;
                const auto readGreek = [&](const char* field) -> std::optional<double> {
                    if (nestedGreeks) {
                        if (auto value = jsonOptDouble(*nestedGreeks, field)) return value;
                    }
                    return jsonOptDouble(row, field);
                };

                vc::OptionContractKey contract;
                contract.underlying = underlyingKey;
                contract.expiry = expiry;
                contract.strikePrice = *strikeOpt;
                contract.right = (optionType == "PE") ? vc::OptionRight::Put : vc::OptionRight::Call;

                vc::OptionQuoteUpdate quote;
                quote.contract = contract;
                quote.timestamp = tsNs;
                quote.ltp = jsonOptDouble(row, "ltp");
                quote.bid = jsonOptDouble(row, "bid");
                quote.ask = jsonOptDouble(row, "ask");
                quote.openInterest = jsonOptDouble(row, "oi");
                quote.delta = readGreek("delta");
                quote.gamma = readGreek("gamma");
                quote.theta = readGreek("theta");
                quote.vega = readGreek("vega");
                quote.impliedVolatility = readGreek("iv");
                if (m_shutdown.load()) return;
                publishOptionQuote(quote);

                if (quote.delta || quote.gamma || quote.theta || quote.vega) {
                    vc::OptionGreeks greeks;
                    greeks.timestamp = tsNs;
                    greeks.delta = quote.delta;
                    greeks.gamma = quote.gamma;
                    greeks.theta = quote.theta;
                    greeks.vega = quote.vega;
                    if (m_shutdown.load()) return;
                    publishOptionGreeks(greeks);
                }
            }
        } catch (const std::exception& exception) {
            vc::log::warn("Fyers option chain JSON parse failed: %s", exception.what());
        }
    });
}

} // namespace vc::brokers
