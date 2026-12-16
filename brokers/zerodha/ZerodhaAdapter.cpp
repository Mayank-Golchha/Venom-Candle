#include "ZerodhaAdapter.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iterator>
#include <limits>
#include <span>
#include <utility>

#include "brokers/BrokerInstrumentMasterCache.h"
#include "brokers/BrokerRegistry.h"
#include "brokers/common/HistoryUtils.h"
#include "brokers/common/JsonHelpers.h"
#include "brokers/common/Totp.h"
#include "nlohmann/json.hpp"
#include "utils/Log.h"

namespace vc::brokers {

namespace {

constexpr std::int64_t kNsPerSecond = 1'000'000'000ll;
constexpr std::int64_t kSecondsPerDay = 86'400ll;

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

std::string firstNonEmpty(const nlohmann::json& object,
                          std::initializer_list<const char*> keys) {
    for (const char* key : keys) {
        const std::string value = trimCopy(common::text(object, key));
        if (!value.empty()) return value;
    }
    return {};
}

std::string maskKey(std::string_view key) {
    if (key.size() <= 4) return std::string(key.size(), '*');
    return std::string(key.substr(0, 2)) + "***" +
           std::string(key.substr(key.size() - 2));
}

bool isAllDigits(std::string_view text) noexcept {
    if (text.empty()) return false;
    for (const unsigned char ch : text) {
        if (!std::isdigit(ch)) return false;
    }
    return true;
}

struct CatalogExchange {
    const char* name;
    const char* cacheKey;
};

constexpr std::array<CatalogExchange, 7> kCatalogExchanges{{
    {"NSE", "zerodha_nse"},
    {"NFO", "zerodha_nfo"},
    {"BSE", "zerodha_bse"},
    {"BFO", "zerodha_bfo"},
    {"MCX", "zerodha_mcx"},
    {"CDS", "zerodha_cds"},
    {"BCD", "zerodha_bcd"},
}};

std::span<const std::string_view> exchangeAliases(std::string_view exchange) {
    static constexpr std::string_view kNse[] = {"NSE", "NSE_EQ", "NSECM",
                                                "NSE_CM", "NSE_CASH"};
    static constexpr std::string_view kNfo[] = {"NFO", "NSE_FNO", "NSEFO",
                                                "NSE_FO", "NFO_FUT", "NFO_OPT"};
    static constexpr std::string_view kBse[] = {"BSE", "BSE_EQ", "BSECM",
                                                "BSE_CM", "BSE_CASH"};
    static constexpr std::string_view kBfo[] = {"BFO", "BSE_FNO", "BSEFO",
                                                "BSE_FO", "BFO_FUT", "BFO_OPT"};
    static constexpr std::string_view kMcx[] = {"MCX", "MCX_COMM", "MCXFO",
                                                "MCX_FO", "MCX_FUT", "MCX_OPT"};
    static constexpr std::string_view kCds[] = {"CDS", "NSE_CURRENCY", "NSE_CUR",
                                                "NSECD", "NSE_CD", "CDS_FUT",
                                                "CDS_OPT"};
    static constexpr std::string_view kBcd[] = {"BCD", "BSE_CURRENCY", "BSE_CUR",
                                                "BSECD", "BSE_CD", "BCD_FUT",
                                                "BCD_OPT"};
    static constexpr std::string_view kIndices[] = {"INDICES", "IDX", "INDEX"};

    const std::string canonical = zerodha::canonicalExchange(exchange);
    if (canonical == "NSE") return kNse;
    if (canonical == "NFO") return kNfo;
    if (canonical == "BSE") return kBse;
    if (canonical == "BFO") return kBfo;
    if (canonical == "MCX" || canonical == "MCXSX") return kMcx;
    if (canonical == "CDS") return kCds;
    if (canonical == "BCD") return kBcd;
    if (canonical == "INDICES") return kIndices;
    return {};
}

std::string quoteKey(std::string_view exchange, std::string_view symbol) {
    std::string key;
    key.reserve(exchange.size() + symbol.size() + 1);
    key.append(exchange.data(), exchange.size());
    key.push_back(':');
    key.append(symbol.data(), symbol.size());
    return key;
}

} // namespace

// ---------------------------------------------------------------------------
// Lifecycle
// ---------------------------------------------------------------------------

ZerodhaAdapter::ZerodhaAdapter(ZerodhaConfig config) : m_config(std::move(config)) {
    m_historyLimiter.setInterval(
        std::chrono::milliseconds(std::max(0, m_config.historyRequestSpacingMs)));
    m_restQuoteLimiter.setInterval(
        std::chrono::milliseconds(std::max(0, m_config.restQuoteRequestSpacingMs)));
    m_optionChainLimiter.setInterval(
        std::chrono::milliseconds(std::max(0, m_config.optionChainRequestSpacingMs)));

    zerodha::ZerodhaRest::Endpoints endpoints;
    endpoints.apiBaseUrl = m_config.apiBaseUrl;
    endpoints.wsUrl = m_config.wsUrl;
    endpoints.loginUrl = m_config.loginUrl;
    m_rest.setEndpoints(std::move(endpoints));
    m_rest.timeoutSeconds = m_config.restTimeoutSeconds;

    zerodha::ZerodhaRest::Credentials restCredentials;
    restCredentials.apiKey = m_config.credentials.apiKey;
    restCredentials.apiSecret = m_config.credentials.apiSecret;
    restCredentials.accessToken = m_config.credentials.accessToken;
    restCredentials.requestToken = m_config.credentials.requestToken;
    restCredentials.userId = m_config.credentials.userId;
    m_rest.setCredentials(std::move(restCredentials));

    startWorkers();
}

ZerodhaAdapter::~ZerodhaAdapter() {
    shutdown();
}

void ZerodhaAdapter::startWorkers() {
    m_historyThread = std::thread([this] { historyWorker(); });
    const std::size_t restCount = std::max<std::size_t>(1, m_config.restWorkerCount);
    m_restThreads.reserve(restCount);
    for (std::size_t i = 0; i < restCount; ++i) {
        m_restThreads.emplace_back([this] { restWorker(); });
    }
}

void ZerodhaAdapter::disconnect() noexcept {
    stopWebSocket();
    {
        std::lock_guard lock(m_mutex);
        for (auto& [generation, sub] : m_subscriptions) {
            m_cancelledGenerations.insert(generation);
            if (sub) {
                sub->active.store(false);
                sub->callback = {};
            }
        }
        m_subscriptions.clear();
        m_tokenToGenerations.clear();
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

void ZerodhaAdapter::shutdown() noexcept {
    if (m_shutdown.exchange(true)) return;
    m_acceptingCallbacks.store(false);
    setDataCallbacks({});

    stopWebSocket();

    {
        std::lock_guard lock(m_mutex);
        for (auto& [generation, sub] : m_subscriptions) {
            m_cancelledGenerations.insert(generation);
            if (sub) {
                sub->active.store(false);
                sub->callback = {};
            }
        }
        m_subscriptions.clear();
        m_tokenToGenerations.clear();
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
    common::wipeSecret(m_config.credentials.apiSecret);
    common::wipeSecret(m_config.credentials.accessToken);
    common::wipeSecret(m_config.credentials.requestToken);
}

// ---------------------------------------------------------------------------
// Credentials & authentication
// ---------------------------------------------------------------------------

void ZerodhaAdapter::setCredentials(ZerodhaCredentials credentials) {
    std::lock_guard lock(m_credMutex);
    m_config.credentials = std::move(credentials);
    zerodha::ZerodhaRest::Credentials restCredentials;
    restCredentials.apiKey = m_config.credentials.apiKey;
    restCredentials.apiSecret = m_config.credentials.apiSecret;
    restCredentials.accessToken = m_config.credentials.accessToken;
    restCredentials.requestToken = m_config.credentials.requestToken;
    restCredentials.userId = m_config.credentials.userId;
    m_rest.setCredentials(std::move(restCredentials));
}

ZerodhaCredentials ZerodhaAdapter::credentials() const {
    std::lock_guard lock(m_credMutex);
    return m_config.credentials;
}

std::string ZerodhaAdapter::lastCredentialError() const {
    std::lock_guard lock(m_credMutex);
    return m_lastCredentialError;
}

std::string ZerodhaAdapter::loginUrl() const {
    return m_rest.loginUrl();
}

bool ZerodhaAdapter::loadCredentials(const std::string& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        std::lock_guard lock(m_credMutex);
        m_lastCredentialError = "Could not open Zerodha credentials file: " + path;
        return false;
    }
    std::string content((std::istreambuf_iterator<char>(input)),
                        std::istreambuf_iterator<char>());
    return loadCredentialsFromJson(content);
}

bool ZerodhaAdapter::loadCredentialsFromJson(std::string_view json) {
    try {
        const auto document = nlohmann::json::parse(json.begin(), json.end());
        if (!document.is_object()) {
            std::lock_guard lock(m_credMutex);
            m_lastCredentialError = "Zerodha credentials must be a JSON object.";
            return false;
        }

        ZerodhaCredentials credentials;
        credentials.apiKey = firstNonEmpty(document, {"api_key", "apiKey"});
        credentials.apiSecret = firstNonEmpty(document, {"api_secret", "apiSecret"});
        credentials.accessToken =
            firstNonEmpty(document, {"access_token", "accessToken"});
        credentials.requestToken =
            firstNonEmpty(document, {"request_token", "requestToken"});
        credentials.userId = firstNonEmpty(document, {"user_id", "userId"});

        if (credentials.apiKey.empty()) {
            std::lock_guard lock(m_credMutex);
            m_lastCredentialError = "Zerodha api_key is required.";
            return false;
        }
        if (credentials.accessToken.empty() &&
            (credentials.requestToken.empty() || credentials.apiSecret.empty())) {
            std::lock_guard lock(m_credMutex);
            m_lastCredentialError =
                "Provide a Zerodha access_token, or a request_token and api_secret "
                "to exchange one.";
            return false;
        }

        if (const std::string value = firstNonEmpty(document, {"api_base_url", "apiBaseUrl"});
            !value.empty())
            m_config.apiBaseUrl = value;
        if (const std::string value = firstNonEmpty(document, {"ws_url", "wsUrl"});
            !value.empty())
            m_config.wsUrl = value;
        if (const std::string value = firstNonEmpty(document, {"login_url", "loginUrl"});
            !value.empty())
            m_config.loginUrl = value;
        if (const std::string value =
                firstNonEmpty(document, {"default_exchange", "defaultExchange"});
            !value.empty())
            m_config.defaultExchange = upperAscii(value);
        if (const auto value = common::optionalInteger(document, "max_instruments");
            value && *value > 0)
            m_config.maxInstrumentsPerConnection = static_cast<std::size_t>(*value);
        if (const auto value =
                common::optionalInteger(document, "history_request_spacing_ms");
            value && *value >= 0)
            m_config.historyRequestSpacingMs = static_cast<int>(*value);
        if (const auto value =
                common::optionalInteger(document, "rest_quote_request_spacing_ms");
            value && *value >= 0)
            m_config.restQuoteRequestSpacingMs = static_cast<int>(*value);
        if (const auto value =
                common::optionalInteger(document, "option_chain_request_spacing_ms");
            value && *value >= 0)
            m_config.optionChainRequestSpacingMs = static_cast<int>(*value);
        if (const auto value = common::optionalInteger(document, "history_max_days");
            value && *value >= 0)
            m_config.historyMaxDaysDefault = static_cast<int>(*value);
        if (document.contains("validate_token_on_connect"))
            m_config.validateTokenOnConnect = common::boolean(
                document, "validate_token_on_connect", m_config.validateTokenOnConnect);

        m_historyLimiter.setInterval(
            std::chrono::milliseconds(std::max(0, m_config.historyRequestSpacingMs)));
        m_restQuoteLimiter.setInterval(
            std::chrono::milliseconds(std::max(0, m_config.restQuoteRequestSpacingMs)));
        m_optionChainLimiter.setInterval(
            std::chrono::milliseconds(std::max(0, m_config.optionChainRequestSpacingMs)));

        zerodha::ZerodhaRest::Endpoints endpoints;
        endpoints.apiBaseUrl = m_config.apiBaseUrl;
        endpoints.wsUrl = m_config.wsUrl;
        endpoints.loginUrl = m_config.loginUrl;
        m_rest.setEndpoints(std::move(endpoints));

        setCredentials(std::move(credentials));
        {
            std::lock_guard lock(m_credMutex);
            m_lastCredentialError.clear();
        }
        return true;
    } catch (const std::exception& exception) {
        std::lock_guard lock(m_credMutex);
        m_lastCredentialError =
            std::string("Invalid Zerodha credentials JSON: ") + exception.what();
        return false;
    }
}

bool ZerodhaAdapter::connect() {
    if (m_shutdown.load()) return false;

    ZerodhaCredentials credentials = this->credentials();
    if (credentials.apiKey.empty()) {
        std::lock_guard lock(m_credMutex);
        m_lastCredentialError = "Zerodha api_key is not configured.";
        return false;
    }

    if (credentials.accessToken.empty()) {
        std::string error;
        if (!m_rest.exchangeRequestToken([this] { return m_shutdown.load(); }, &error)) {
            std::lock_guard lock(m_credMutex);
            m_lastCredentialError =
                error.empty() ? "Zerodha token exchange failed." : error;
            return false;
        }
        const auto updated = m_rest.credentials();
        {
            std::lock_guard lock(m_credMutex);
            m_config.credentials.accessToken = updated.accessToken;
            m_config.credentials.requestToken.clear();
            m_lastCredentialError.clear();
        }
        vc::log::info("Zerodha access token exchanged for api key %s",
                      maskKey(credentials.apiKey).c_str());
        return true;
    }

    if (m_config.validateTokenOnConnect) {
        std::string error;
        if (!m_rest.validateProfile([this] { return m_shutdown.load(); }, &error)) {
            std::lock_guard lock(m_credMutex);
            m_lastCredentialError =
                error.empty() ? "Zerodha access token validation failed." : error;
            return false;
        }
    }

    {
        std::lock_guard lock(m_credMutex);
        m_lastCredentialError.clear();
    }
    vc::log::info("Zerodha session ready for api key %s (access token configured)",
                  maskKey(credentials.apiKey).c_str());
    return true;
}

bool ZerodhaAdapter::exchangeRequestToken() {
    std::string error;
    if (m_rest.exchangeRequestToken([this] { return m_shutdown.load(); }, &error)) {
        const auto updated = m_rest.credentials();
        std::lock_guard lock(m_credMutex);
        m_config.credentials.accessToken = updated.accessToken;
        m_config.credentials.requestToken.clear();
        m_lastCredentialError.clear();
        return true;
    }
    std::lock_guard lock(m_credMutex);
    m_lastCredentialError = error.empty() ? "Zerodha token exchange failed." : error;
    return false;
}

bool ZerodhaAdapter::connectWithCredentials(std::string_view json, std::string& error) {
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

std::size_t ZerodhaAdapter::availableLiveSubscriptionSlots() const noexcept {
    std::lock_guard lock(m_mutex);
    const std::size_t maxSlots = maxLiveSubscriptions();
    const std::size_t used = m_tokenToGenerations.size();
    return used >= maxSlots ? 0 : (maxSlots - used);
}

bool ZerodhaAdapter::hasActiveSubscriptions() const {
    std::lock_guard lock(m_mutex);
    return !m_subscriptions.empty();
}

void ZerodhaAdapter::promotePrimaryLocked() {
    std::uint64_t latest = 0;
    for (const auto& [generation, sub] : m_subscriptions) {
        if (sub && sub->active.load() && generation > latest) latest = generation;
    }
    m_primaryGeneration.store(latest);
}

void ZerodhaAdapter::subscribeLive(const std::string& symbol, std::uint64_t generation,
                                   LiveCallback callback) {
    vc::Instrument instrument;
    instrument.symbol = symbol;
    instrument.exchange = m_config.defaultExchange;
    subscribeInternal(instrument, generation, std::move(callback));
}

void ZerodhaAdapter::subscribeLive(const vc::Instrument& instrument,
                                   std::uint64_t generation, LiveCallback callback) {
    subscribeInternal(instrument, generation, std::move(callback));
}

void ZerodhaAdapter::subscribeInternal(const vc::Instrument& instrument,
                                       std::uint64_t generation,
                                       LiveCallback callback) {
    if (m_shutdown.load() || !callback) return;

    vc::Instrument target = instrument;
    if (target.exchange.empty()) target.exchange = m_config.defaultExchange;
    if (target.symbol.empty() && target.id.empty()) return;

    if (const auto resolved = resolveInstrument(target);
        resolved && !resolved->token.empty()) {
        subscribeResolved(target, *resolved, generation, std::move(callback));
        return;
    }

    // Symbol-only instruments need the instrument master to find their numeric
    // token. Do that on the REST worker so subscription setup never blocks the
    // caller.
    runRestTask([this, target, generation, callback = std::move(callback)]() mutable {
        if (m_shutdown.load()) return;
        downloadInstrumentCatalog();
        const auto resolved = resolveInstrument(target);
        if (!resolved || resolved->token.empty()) {
            vc::log::warn("Zerodha: could not resolve %s on %s",
                          target.symbol.c_str(), target.exchange.c_str());
            return;
        }
        subscribeResolved(target, *resolved, generation, std::move(callback));
    });
}

void ZerodhaAdapter::subscribeResolved(const vc::Instrument& instrument,
                                       const ResolvedInstrument& resolved,
                                       std::uint64_t generation, LiveCallback callback) {
    if (m_shutdown.load() || !callback || resolved.token.empty()) return;

    removeLiveSubscription(generation);

    auto sub = std::make_shared<Subscription>();
    sub->generation = generation;
    sub->instrument = instrument;
    sub->token = resolved.token;
    sub->tokenKey = resolved.token;
    if (sub->instrument.exchange.empty())
        sub->instrument.exchange = resolved.exchange;
    if (sub->instrument.symbol.empty())
        sub->instrument.symbol = resolved.symbol;
    sub->callback = std::move(callback);
    sub->option = optionMetaFor(resolved);

    bool needWireSubscribe = false;
    bool rejected = false;
    {
        std::lock_guard lock(m_mutex);
        const auto existing = m_tokenToGenerations.find(sub->tokenKey);
        if (existing == m_tokenToGenerations.end() &&
            m_tokenToGenerations.size() >= maxLiveSubscriptions()) {
            rejected = true;
        } else {
            m_cancelledGenerations.erase(generation);
            m_subscriptions[generation] = sub;
            auto& generations = m_tokenToGenerations[sub->tokenKey];
            needWireSubscribe = generations.empty();
            generations.insert(generation);
            if (m_depthBooks.find(sub->tokenKey) == m_depthBooks.end()) {
                auto book = std::make_shared<common::DepthBook>();
                book->reserve(zerodha::kMaxDepthLevels, zerodha::kMaxDepthLevels);
                m_depthBooks.emplace(sub->tokenKey, std::move(book));
            }
            promotePrimaryLocked();
        }
    }
    if (rejected) {
        vc::log::warn("Zerodha: live subscription limit reached (%zu); %s not added",
                      maxLiveSubscriptions(), sub->token.c_str());
        return;
    }

    ensureWebSocket();
    if (needWireSubscribe && isAllDigits(sub->token)) {
        const std::uint32_t token =
            static_cast<std::uint32_t>(std::stoul(sub->token));
        sendTokenSubscription(token, true);
    }
}

void ZerodhaAdapter::unsubscribe(std::uint64_t generation) noexcept {
    removeLiveSubscription(generation);
}

void ZerodhaAdapter::removeLiveSubscription(std::uint64_t generation) noexcept {
    std::string tokenToUnsubscribe;
    bool emptyAfterRemove = false;
    {
        std::lock_guard lock(m_mutex);
        m_cancelledGenerations.insert(generation);
        const auto it = m_subscriptions.find(generation);
        if (it == m_subscriptions.end()) return;
        const std::string tokenKey = it->second ? it->second->tokenKey : std::string{};
        if (it->second) {
            it->second->active.store(false);
            it->second->callback = {};
        }
        m_subscriptions.erase(it);

        if (!tokenKey.empty()) {
            auto tokenIt = m_tokenToGenerations.find(tokenKey);
            if (tokenIt != m_tokenToGenerations.end()) {
                tokenIt->second.erase(generation);
                if (tokenIt->second.empty()) {
                    m_tokenToGenerations.erase(tokenIt);
                    m_depthBooks.erase(tokenKey);
                    tokenToUnsubscribe = tokenKey;
                }
            }
        }
        promotePrimaryLocked();
        emptyAfterRemove = m_subscriptions.empty();
    }

    if (!tokenToUnsubscribe.empty() && m_wsStarted.load() &&
        isAllDigits(tokenToUnsubscribe)) {
        const std::uint32_t token =
            static_cast<std::uint32_t>(std::stoul(tokenToUnsubscribe));
        sendTokenSubscription(token, false);
    }

    // Stopping the transport joins its callback thread, so never do it from
    // inside a feed callback. Queue the teardown on the REST worker instead.
    if (emptyAfterRemove) {
        runRestTask([this] {
            if (!hasActiveSubscriptions()) stopWebSocket();
        });
    }
}

std::vector<std::string> ZerodhaAdapter::buildSubscribePayloads() const {
    std::vector<std::uint32_t> tokens;
    {
        std::lock_guard lock(m_mutex);
        tokens.reserve(m_tokenToGenerations.size());
        for (const auto& [tokenKey, generations] : m_tokenToGenerations) {
            if (generations.empty() || !isAllDigits(tokenKey)) continue;
            tokens.push_back(static_cast<std::uint32_t>(std::stoul(tokenKey)));
        }
    }

    std::vector<std::string> payloads;
    for (std::size_t offset = 0; offset < tokens.size();
         offset += zerodha::kMaxInstrumentsPerMessage) {
        const std::size_t end =
            std::min(tokens.size(), offset + zerodha::kMaxInstrumentsPerMessage);
        const std::span<const std::uint32_t> chunk(tokens.data() + offset,
                                                   end - offset);
        payloads.push_back(zerodha::subscribeMessage(chunk, true));
        payloads.push_back(zerodha::modeMessage("full", chunk));
    }
    return payloads;
}

void ZerodhaAdapter::sendTokenSubscription(std::uint32_t token, bool subscribe) {
    if (!m_wsStarted.load()) return;
    const std::array<std::uint32_t, 1> tokens{{token}};
    m_ws.send(zerodha::subscribeMessage(tokens, subscribe));
    if (subscribe) m_ws.send(zerodha::modeMessage("full", tokens));
}

void ZerodhaAdapter::ensureWebSocket() {
    if (m_shutdown.load()) return;
    std::lock_guard lock(m_wsMutex);
    if (m_wsStarted.load()) return;

    const auto credentials = m_rest.credentials();
    if (credentials.accessToken.empty() || credentials.apiKey.empty()) {
        vc::log::warn("Zerodha: missing api key or access token; live feed stays disconnected");
        return;
    }

    std::string url = m_config.wsUrl;
    url += url.find('?') == std::string::npos ? "?" : "&";
    url += "api_key=";
    url += zerodha::urlEncode(credentials.apiKey);
    url += "&access_token=";
    url += zerodha::urlEncode(credentials.accessToken);

    zerodha::ZerodhaWebSocket::Options options;
    options.url = url;
    // Kite sends a one-byte heartbeat when idle and accepts JSON control
    // frames only; do not send text heartbeats.
    options.heartbeatSeconds = 0;
    options.connectTimeoutSeconds = m_config.webSocketConnectTimeoutSeconds;
    options.reconnectInitialMs = m_config.reconnectInitialMs;
    options.reconnectMaxMs = m_config.reconnectMaxMs;
    options.tlsVerifyPeer = m_config.webSocketTlsVerifyPeer;
    options.tlsCaPath = m_config.webSocketTlsCaPath;
    options.resubscribe = [this] { return buildSubscribePayloads(); };

    zerodha::ZerodhaWebSocket::Callbacks callbacks;
    callbacks.onBinary = [this](std::span<const std::byte> data) { onWsBinary(data); };
    callbacks.onText = [this](std::string_view text) { onWsText(text); };
    callbacks.onError = [](std::string_view message) {
        vc::log::warn("Zerodha WebSocket error: %.*s",
                      static_cast<int>(message.size()), message.data());
    };
    callbacks.onClose = [] {};

    m_ws.setOptions(std::move(options));
    m_ws.setCallbacks(std::move(callbacks));
    if (m_ws.start()) m_wsStarted.store(true);
}

void ZerodhaAdapter::stopWebSocket() {
    std::lock_guard lock(m_wsMutex);
    if (!m_wsStarted.exchange(false)) return;
    m_ws.stop();
}

void ZerodhaAdapter::onWsBinary(std::span<const std::byte> data) {
    if (m_shutdown.load() || !m_acceptingCallbacks.load()) return;
    // Kite sends a one-byte heartbeat frame when there is no data.
    if (data.size() < 2) return;
    if (!zerodha::decodeMessage(data, &ZerodhaAdapter::packetVisitor, this)) {
        vc::log::warn("Zerodha: dropped malformed feed frame (%zu bytes)", data.size());
    }
}

void ZerodhaAdapter::onWsText(std::string_view text) {
    if (text.empty()) return;
    try {
        const auto document = nlohmann::json::parse(text.begin(), text.end());
        if (!document.is_object()) return;
        const std::string type = common::text(document, "type");
        if (type == "error") {
            vc::log::warn("Zerodha feed error: %s",
                          common::text(document, "data").c_str());
        }
    } catch (...) {
        // Ignore non-JSON control text.
    }
}

bool ZerodhaAdapter::packetVisitor(void* context, const zerodha::TickPacket& packet) {
    auto* self = static_cast<ZerodhaAdapter*>(context);
    if (!self || self->m_shutdown.load()) return false;
    self->handlePacket(packet);
    return true;
}

void ZerodhaAdapter::handlePacket(const zerodha::TickPacket& packet) {
    if (packet.mode == zerodha::PacketMode::Unknown) return;

    m_tokenScratch = std::to_string(packet.token);
    m_matchingSubscriptions.clear();
    m_matchingDepthBook.reset();

    bool isPrimary = false;
    {
        std::lock_guard lock(m_mutex);
        const auto tokenIt = m_tokenToGenerations.find(m_tokenScratch);
        if (tokenIt == m_tokenToGenerations.end()) return;
        const auto bookIt = m_depthBooks.find(m_tokenScratch);
        if (bookIt != m_depthBooks.end()) m_matchingDepthBook = bookIt->second;
        const std::uint64_t primary = m_primaryGeneration.load();
        for (const std::uint64_t generation : tokenIt->second) {
            const auto subIt = m_subscriptions.find(generation);
            if (subIt != m_subscriptions.end() && subIt->second &&
                subIt->second->active.load()) {
                m_matchingSubscriptions.push_back(subIt->second);
                if (generation == primary) isPrimary = true;
            }
        }
    }
    if (m_matchingSubscriptions.empty()) return;

    if (packet.previousClose > 0.0) {
        for (const auto& sub : m_matchingSubscriptions) sub->previousClose = packet.previousClose;
    }

    const std::int64_t packetTsNs = packet.timestampNs > 0 ? packet.timestampNs : nowNs();

    if (packet.depthLevels > 0 && m_matchingDepthBook) {
        zerodha::applyDepth(*m_matchingDepthBook, packet);
        if (isPrimary) publishDepth(m_matchingDepthBook->levels(), packetTsNs);
    }

    double bestBid = 0.0;
    double bestAsk = 0.0;
    if (m_matchingDepthBook) {
        const auto bids = m_matchingDepthBook->bids();
        const auto asks = m_matchingDepthBook->asks();
        if (!bids.empty()) bestBid = bids.front().price;
        if (!asks.empty()) bestAsk = asks.front().price;
    }

    if (packet.hasLtp) {
        for (const auto& sub : m_matchingSubscriptions) {
            if (!sub->option) continue;
            vc::OptionQuoteUpdate update;
            update.contract.underlying = sub->option->underlyingKey;
            update.contract.expiry = sub->option->expiryNs;
            update.contract.strikePrice = sub->option->strike;
            update.contract.right = sub->option->right;
            update.timestamp = packetTsNs;
            if (packet.ltp > 0.0) update.ltp = packet.ltp;
            if (packet.mode == zerodha::PacketMode::Full)
                update.openInterest = packet.openInterest;
            if (bestBid > 0.0) update.bid = bestBid;
            if (bestAsk > 0.0) update.ask = bestAsk;
            publishOptionQuote(update);
            break;
        }
    }

    if (!packet.hasLtp || packet.ltp <= 0.0) return;

    vc::Tick tick;
    tick.timestamp = packetTsNs;
    tick.price = packet.ltp;
    tick.quantity = packet.lastQuantity;
    if (bestBid > 0.0) tick.bid = bestBid;
    if (bestAsk > 0.0) tick.ask = bestAsk;
    if (packet.previousClose > 0.0) tick.previousClose = packet.previousClose;

    bool optionTradeChanged = false;
    std::shared_ptr<Subscription> optionSub;
    for (const auto& sub : m_matchingSubscriptions) {
        const bool changed = !sub->hasLastQuote || sub->lastPrice != tick.price ||
                             sub->lastVolume != packet.volume ||
                             sub->lastQuantity != tick.quantity ||
                             sub->lastTimestampNs != tick.timestamp;
        if (!changed) continue;
        sub->hasLastQuote = true;
        sub->lastPrice = tick.price;
        sub->lastVolume = packet.volume;
        sub->lastQuantity = tick.quantity;
        sub->lastTimestampNs = tick.timestamp;

        vc::Tick current = tick;
        if (current.previousClose <= 0.0 && sub->previousClose > 0.0)
            current.previousClose = sub->previousClose;
        emitTick(sub, current);

        if (sub->option && !optionSub) {
            optionTradeChanged = true;
            optionSub = sub;
        }
    }

    if (optionTradeChanged && optionSub && optionSub->option && tick.quantity > 0.0) {
        const double multiplier =
            optionSub->option->multiplier > 0.0 ? optionSub->option->multiplier : 1.0;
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

void ZerodhaAdapter::emitTick(const std::shared_ptr<Subscription>& subscription,
                              const vc::Tick& tick) {
    if (!subscription || !subscription->active.load() ||
        !m_acceptingCallbacks.load())
        return;
    if (cancelled(subscription->generation)) return;
    if (subscription->callback)
        subscription->callback(subscription->generation, tick);
}

void ZerodhaAdapter::publishDepth(std::span<const vc::MarketDepthLevel> levels, vc::TimestampNs timestamp) {
    if (!m_acceptingCallbacks.load() || m_shutdown.load()) return;
    publishMarketDepth(levels, timestamp);
}

// ---------------------------------------------------------------------------
// History
// ---------------------------------------------------------------------------

void ZerodhaAdapter::requestHistory(const vc::MarketHistoryRequest& request,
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

bool ZerodhaAdapter::cancelled(std::uint64_t generation) const {
    std::lock_guard lock(m_mutex);
    if (m_cancelledGenerations.contains(generation)) return true;
    const auto it = m_subscriptions.find(generation);
    if (it != m_subscriptions.end() && it->second && !it->second->active.load())
        return true;
    return false;
}

void ZerodhaAdapter::finishHistory(std::uint64_t generation) noexcept {
    std::lock_guard lock(m_mutex);
    const auto it = m_pendingHistory.find(generation);
    if (it == m_pendingHistory.end()) return;
    if (it->second <= 1) m_pendingHistory.erase(it);
    else --it->second;
}

void ZerodhaAdapter::historyWorker() {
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

bool ZerodhaAdapter::throttleHistory(std::uint64_t generation) {
    return m_historyLimiter.acquire([this, generation] {
        return m_shutdown.load() || cancelled(generation);
    });
}

void ZerodhaAdapter::runHistory(HistoryJob job) {
    HistoryFinish finish{*this, job.request.generation};
    const std::uint64_t generation = job.request.generation;
    const auto deliver = [&](vc::MarketHistory history) {
        if (m_shutdown.load() || cancelled(generation) ||
            !m_acceptingCallbacks.load())
            return;
        if (job.callback) job.callback(generation, std::move(history));
    };

    if (m_shutdown.load() || cancelled(generation) || !job.callback) return;

    const std::int64_t tfSeconds = job.request.timeframe.secondsCount();
    const auto resolution = zerodha::chooseResolution(tfSeconds);
    if (!resolution) {
        vc::MarketHistory empty;
        empty.success = false;
        deliver(std::move(empty));
        return;
    }

    vc::Instrument instrument = job.request.instrument;
    if (instrument.symbol.empty()) instrument.symbol = job.request.symbol;
    if (instrument.exchange.empty()) instrument.exchange = m_config.defaultExchange;

    if (catalogEmpty()) downloadInstrumentCatalog();
    const auto resolved = resolveInstrument(instrument);
    if (!resolved || resolved->token.empty()) {
        vc::log::warn("Zerodha history: could not resolve %s on %s",
                      instrument.symbol.c_str(), instrument.exchange.c_str());
        vc::MarketHistory empty;
        empty.success = false;
        deliver(std::move(empty));
        return;
    }

    const std::int64_t toNs = nowNs();
    std::int64_t fromNs = 0;
    if (job.request.afterTime) {
        fromNs = *job.request.afterTime;
    } else {
        const std::int64_t providerDays = resolution->maxDaysPerRequest;
        const std::int64_t maxDays = m_config.historyMaxDaysDefault > 0
            ? std::min<std::int64_t>(m_config.historyMaxDaysDefault, providerDays)
            : providerDays;
        fromNs = toNs - maxDays * kSecondsPerDay * kNsPerSecond;
    }
    if (fromNs > toNs) fromNs = toNs;

    std::vector<vc::Candle> raw;
    if (!fetchCandlesChunked(*resolved, *resolution, fromNs, toNs, generation, raw)) {
        vc::MarketHistory failure;
        failure.success = false;
        deliver(std::move(failure));
        return;
    }

    raw.erase(std::remove_if(raw.begin(), raw.end(),
                             [&](const vc::Candle& candle) {
                                 return candle.openTime < fromNs ||
                                        candle.openTime > toNs;
                             }),
              raw.end());
    common::sortAndDedupeCandles(raw);
    if (!resolution->native)
        common::rebucketCandles(raw, std::max<std::int64_t>(1, tfSeconds) * kNsPerSecond);
    if (job.request.afterTime)
        common::filterCandlesFrom(raw, *job.request.afterTime);

    vc::MarketHistory result;
    result.candles = std::move(raw);
    result.success = true;
    deliver(std::move(result));
}

bool ZerodhaAdapter::fetchCandlesChunked(const ResolvedInstrument& resolved,
                                         const zerodha::Resolution& resolution,
                                         std::int64_t fromNs, std::int64_t toNs,
                                         std::uint64_t generation,
                                         std::vector<vc::Candle>& out) {
    const std::int64_t chunkNs =
        std::max<std::int64_t>(1, resolution.maxDaysPerRequest) *
        kSecondsPerDay * kNsPerSecond;

    common::HistoryChunker chunker(fromNs, toNs, chunkNs);
    common::TimeRange range;
    while (chunker.next(range)) {
        if (m_shutdown.load() || cancelled(generation)) return false;

        zerodha::ZerodhaRest::HistoryRequest request;
        request.instrumentToken = resolved.token;
        request.intervalName = resolution.intervalName;
        request.fromDateTime = zerodha::formatDateTimeIst(range.beginNs);
        request.toDateTime = zerodha::formatDateTimeIst(range.endNs);
        request.continuous = false;
        request.openInterest = zerodha::isDerivativeSegment(resolved.exchange);

        bool ok = false;
        std::string error;
        for (int attempt = 0; attempt < 2; ++attempt) {
            if (!throttleHistory(generation)) return false;
            std::vector<vc::Candle> chunk;
            ok = m_rest.history(
                request, chunk,
                [this, generation] {
                    return m_shutdown.load() || cancelled(generation);
                },
                &error);
            if (ok) {
                out.insert(out.end(), std::make_move_iterator(chunk.begin()),
                           std::make_move_iterator(chunk.end()));
                break;
            }
            if (m_shutdown.load() || cancelled(generation)) return false;
            m_historyLimiter.deferFor(std::chrono::milliseconds(2'000));
            if (attempt == 0) {
                vc::log::warn("Zerodha history chunk retry (%s %s): %s",
                              resolved.token.c_str(), request.fromDateTime.c_str(),
                              error.c_str());
            }
        }
        if (!ok) {
            vc::log::warn("Zerodha history chunk failed (%s %s): %s",
                          resolved.token.c_str(), request.fromDateTime.c_str(),
                          error.c_str());
            return false;
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// REST worker & quotes
// ---------------------------------------------------------------------------

void ZerodhaAdapter::restWorker() {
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

void ZerodhaAdapter::runRestTask(std::function<void()> task) {
    if (m_shutdown.load() || !task) return;
    {
        std::lock_guard lock(m_restMutex);
        if (m_restStop) return;
        m_restQueue.push_back(std::move(task));
    }
    m_restCv.notify_one();
}

void ZerodhaAdapter::requestRestLiveQuotes(std::vector<vc::Instrument> instruments,
                                           RestLiveQuotesCallback callback) {
    if (!callback) return;
    if (m_shutdown.load() || instruments.empty()) {
        callback({});
        return;
    }

    runRestTask([this, instruments = std::move(instruments),
                 callback = std::move(callback)]() mutable {
        if (catalogEmpty()) downloadInstrumentCatalog();

        std::vector<RestLiveQuote> results;
        const std::size_t batchSize =
            std::max<std::size_t>(1, restLiveQuoteBatchSize());

        for (std::size_t offset = 0; offset < instruments.size();
             offset += batchSize) {
            if (m_shutdown.load()) break;
            if (!m_restQuoteLimiter.acquire(
                    [this] { return m_restStop || m_shutdown.load(); }))
                break;

            const std::size_t end =
                std::min(instruments.size(), offset + batchSize);
            std::vector<zerodha::ZerodhaRest::QuoteRequest> requests;
            std::unordered_map<std::string, vc::Instrument> byKey;
            requests.reserve(end - offset);
            byKey.reserve(end - offset);

            for (std::size_t i = offset; i < end; ++i) {
                const auto resolved = resolveInstrument(instruments[i]);
                if (!resolved || resolved->symbol.empty()) continue;
                const std::string key = quoteKey(resolved->exchange, resolved->symbol);
                if (byKey.emplace(key, instruments[i]).second)
                    requests.push_back({resolved->exchange, resolved->symbol});
            }
            if (requests.empty()) continue;

            std::vector<zerodha::ZerodhaRest::RestQuote> quotes;
            std::string error;
            if (!m_rest.quotes(
                    requests, quotes,
                    [this] { return m_restStop || m_shutdown.load(); }, &error)) {
                vc::log::warn("Zerodha REST quotes failed: %s", error.c_str());
                continue;
            }

            const std::int64_t fallbackTs = nowNs();
            for (const auto& quote : quotes) {
                const auto instrumentIt =
                    byKey.find(quoteKey(quote.exchange, quote.symbol));
                if (instrumentIt == byKey.end()) continue;
                RestLiveQuote item;
                item.instrument = instrumentIt->second;
                item.tick.timestamp =
                    quote.lastTradeTimeNs > 0 ? quote.lastTradeTimeNs
                    : (quote.timestampNs > 0 ? quote.timestampNs : fallbackTs);
                item.tick.price = quote.ltp;
                item.tick.previousClose = quote.previousClose;
                item.tick.bid = quote.bid;
                item.tick.ask = quote.ask;
                results.push_back(std::move(item));
            }
        }

        if (m_acceptingCallbacks.load() && !m_shutdown.load())
            callback(std::move(results));
    });
}

// ---------------------------------------------------------------------------
// Instrument catalog & options
// ---------------------------------------------------------------------------

std::size_t ZerodhaAdapter::refreshInstrumentCatalog() {
    return downloadInstrumentCatalog();
}

std::vector<vc::Instrument> ZerodhaAdapter::instruments() const {
    std::lock_guard lock(m_mutex);
    std::vector<vc::Instrument> out;
    out.reserve(m_catalog.size());
    for (const auto& record : m_catalog) out.push_back(record.instrument);
    return out;
}

std::vector<vc::Instrument> ZerodhaAdapter::chartInstruments() {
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

std::optional<vc::Instrument> ZerodhaAdapter::lookupInstrument(
    const std::string& exchange, const std::string& symbol) {
    if (catalogEmpty()) downloadInstrumentCatalog();
    const std::string canonical = zerodha::canonicalExchange(exchange);
    if (canonical.empty()) return std::nullopt;
    const std::string target = trimCopy(symbol);
    if (target.empty()) return std::nullopt;

    std::lock_guard lock(m_mutex);
    const auto find = [&](std::string_view candidate) -> std::optional<vc::Instrument> {
        for (const std::string_view alias : exchangeAliases(canonical)) {
            const auto it = m_resolvedBySymbol.find(
                quoteKey(alias, candidate));
            if (it == m_resolvedBySymbol.end()) continue;
            const auto instrumentIt = m_instrumentByToken.find(it->second.token);
            if (instrumentIt != m_instrumentByToken.end()) return instrumentIt->second;
        }
        return std::nullopt;
    };
    if (auto found = find(target)) return found;
    const std::string upper = upperAscii(target);
    if (upper != target) {
        if (auto found = find(upper)) return found;
    }
    // Chart search may ask for "NIFTY" while Kite's index symbol is "NIFTY 50".
    const auto underlyingIt =
        m_underlyingByCode.find(zerodha::underlyingCode(target));
    if (underlyingIt != m_underlyingByCode.end())
        return underlyingIt->second;
    return std::nullopt;
}

std::size_t ZerodhaAdapter::downloadInstrumentCatalog() {
    {
        std::unique_lock lock(m_catalogLoadMutex);
        if (m_catalogLoading) {
            m_catalogLoadCv.wait(lock, [this] {
                return !m_catalogLoading || m_shutdown.load();
            });
            std::lock_guard dataLock(m_mutex);
            return m_catalogRecords;
        }
        if (m_catalogAttempted) {
            std::lock_guard dataLock(m_mutex);
            if (!m_catalog.empty()) return m_catalogRecords;
        }
        m_catalogLoading = true;
    }

    std::vector<zerodha::InstrumentRecord> parsed;
    for (const auto& exchange : kCatalogExchanges) {
        if (m_shutdown.load()) break;
        std::string csv;
        if (auto cached = BrokerInstrumentMasterCache::loadFresh(exchange.cacheKey)) {
            csv = std::move(*cached);
        } else {
            const auto response = m_rest.downloadInstruments(
                exchange.name, [this] { return m_shutdown.load(); },
                m_config.masterTimeoutSeconds);
            if (response.ok() && !response.body.empty()) {
                (void)BrokerInstrumentMasterCache::store(exchange.cacheKey,
                                                          response.body);
                csv = response.body;
            } else if (auto stale =
                           BrokerInstrumentMasterCache::loadMostRecent(exchange.cacheKey)) {
                csv = std::move(*stale);
            }
        }
        if (!csv.empty()) (void)zerodha::parseInstrumentCsv(csv, parsed);
    }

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
    vc::log::info("Zerodha instrument catalog loaded: %zu records", count);
    return count;
}

void ZerodhaAdapter::rebuildCatalogIndexes() {
    m_optionMetaByToken.clear();
    m_underlyingByCode.clear();
    m_resolvedBySymbol.clear();
    m_instrumentByToken.clear();
    m_instrumentTypeByToken.clear();

    std::unordered_set<std::string> optionUnderlyings;
    for (const auto& record : m_catalog) {
        if (record.isOption && !record.underlyingCode.empty())
            optionUnderlyings.insert(record.underlyingCode);
    }

    for (auto& record : m_catalog) {
        const std::string& token = record.instrument.id;
        m_instrumentTypeByToken[token] = record.instrumentType;

        ResolvedInstrument resolved;
        resolved.token = token;
        resolved.exchange = record.exchange;
        resolved.symbol = record.instrument.symbol;
        resolved.instrumentType = record.instrumentType;
        resolved.isIndex = record.isIndex;

        for (const std::string_view alias : exchangeAliases(record.exchange)) {
            m_resolvedBySymbol[quoteKey(alias, record.instrument.symbol)] = resolved;
        }
        m_resolvedBySymbol[quoteKey(record.exchange, record.instrument.symbol)] =
            resolved;

        if (!record.isOption && !record.isFuture) {
            const std::string& code = record.underlyingCode;
            if (!code.empty()) {
                if (optionUnderlyings.contains(code))
                    record.instrument.supportsOptions = true;
                m_underlyingByCode.try_emplace(code, record.instrument);
            }
        }
        m_instrumentByToken[token] = record.instrument;
    }

    // Underlyings are recorded on first sight (the try_emplace above). Catalog
    // order starts with NSE, so a stock listed on both NSE and BSE keeps its
    // NSE identity, which is what options and the chart normally reference.

    for (const auto& record : m_catalog) {
        if (!record.isOption) continue;
        auto meta = std::make_shared<OptionMeta>();
        meta->underlyingCode = record.underlyingCode;
        const auto underlyingIt = m_underlyingByCode.find(record.underlyingCode);
        meta->underlyingKey = underlyingIt != m_underlyingByCode.end()
            ? underlyingIt->second.cacheKey()
            : record.underlyingCode;
        meta->expiryNs = record.expiryNs;
        meta->strike = record.strike;
        meta->right = record.right;
        meta->multiplier = record.instrument.contractMultiplier;
        m_optionMetaByToken[record.instrument.id] = std::move(meta);
    }
}

std::shared_ptr<const ZerodhaAdapter::OptionMeta> ZerodhaAdapter::optionMetaFor(
    const ResolvedInstrument& resolved) const {
    std::lock_guard lock(m_mutex);
    const auto it = m_optionMetaByToken.find(resolved.token);
    return it != m_optionMetaByToken.end() ? it->second : nullptr;
}

std::string ZerodhaAdapter::underlyingCodeFor(const vc::Instrument& instrument) const {
    if (!instrument.symbol.empty()) return zerodha::underlyingCode(instrument.symbol);
    if (!instrument.name.empty() && instrument.id.empty())
        return zerodha::underlyingCode(instrument.name);

    std::lock_guard lock(m_mutex);
    const std::string token = trimCopy(instrument.id);
    if (!token.empty()) {
        if (const auto optionIt = m_optionMetaByToken.find(token);
            optionIt != m_optionMetaByToken.end())
            return optionIt->second->underlyingCode;
        if (const auto instrumentIt = m_instrumentByToken.find(token);
            instrumentIt != m_instrumentByToken.end())
            return zerodha::underlyingCode(instrumentIt->second.symbol);
    }
    return {};
}

vc::Instrument ZerodhaAdapter::underlyingInstrumentFor(const std::string& code) const {
    std::lock_guard lock(m_mutex);
    const auto it = m_underlyingByCode.find(code);
    return it != m_underlyingByCode.end() ? it->second : vc::Instrument{};
}

void ZerodhaAdapter::requestOptionInstruments(
    const std::vector<vc::Instrument>& underlyings,
    OptionInstrumentsCallback callback) {
    if (!callback) return;
    if (m_shutdown.load() || underlyings.empty()) {
        callback({});
        return;
    }

    runRestTask([this, underlyings, callback = std::move(callback)]() mutable {
        downloadInstrumentCatalog();

        std::unordered_map<std::string, vc::Instrument> wanted;
        for (const auto& underlying : underlyings) {
            const std::string code = underlyingCodeFor(underlying);
            if (!code.empty()) wanted.try_emplace(code, underlying);
        }

        std::vector<OptionInstrument> out;
        {
            std::lock_guard lock(m_mutex);
            for (const auto& record : m_catalog) {
                if (!record.isOption) continue;
                const auto it = wanted.find(record.underlyingCode);
                if (it == wanted.end()) continue;
                OptionInstrument option;
                option.instrument = record.instrument;
                option.underlying = it->second;
                option.expiry = record.expiryNs;
                option.strike = record.strike;
                option.right = record.right;
                option.contractMultiplier = record.instrument.contractMultiplier;
                out.push_back(std::move(option));
            }
        }

        if (m_acceptingCallbacks.load() && !m_shutdown.load())
            callback(std::move(out));
    });
}

void ZerodhaAdapter::requestOptionGreeks(const vc::Instrument& underlying,
                                         vc::TimestampNs expiry) {
    if (m_shutdown.load()) return;

    vc::Instrument target = underlying;
    if (target.exchange.empty()) target.exchange = m_config.defaultExchange;
    const std::string underlyingKey = target.cacheKey();
    const std::string code = underlyingCodeFor(target);

    runRestTask([this, target, expiry, underlyingKey, code] {
        if (catalogEmpty()) downloadInstrumentCatalog();
        if (code.empty()) {
            vc::log::warn("Zerodha option quotes: could not resolve %s",
                          target.symbol.c_str());
            return;
        }

        std::int64_t selectedExpiry = expiry;
        // Copy the contract metadata instead of holding pointers into the
        // catalog: a concurrent refresh replaces the catalog vector.
        struct Candidate {
            std::string exchange;
            std::string symbol;
            std::int64_t expiryNs = 0;
            double strike = 0.0;
            vc::OptionRight right = vc::OptionRight::Call;
        };
        std::vector<Candidate> options;
        {
            std::lock_guard lock(m_mutex);
            for (const auto& record : m_catalog) {
                if (!record.isOption || record.underlyingCode != code) continue;
                options.push_back(Candidate{record.exchange, record.instrument.symbol,
                                            record.expiryNs, record.strike,
                                            record.right});
            }
        }
        if (options.empty()) return;

        if (selectedExpiry <= 0) {
            const std::int64_t now = nowNs();
            std::int64_t nearest = 0;
            for (const auto& option : options) {
                // Expiry is a calendar date stored at UTC midnight; keep the
                // contract selectable for the whole expiry day.
                if (option.expiryNs + kSecondsPerDay * kNsPerSecond < now) continue;
                if (nearest == 0 || option.expiryNs < nearest)
                    nearest = option.expiryNs;
            }
            selectedExpiry = nearest;
        }

        std::vector<Candidate> selected;
        selected.reserve(options.size());
        for (const auto& option : options) {
            if (selectedExpiry <= 0 || option.expiryNs == selectedExpiry)
                selected.push_back(option);
        }
        if (selected.empty()) return;

        std::unordered_map<std::string, Candidate> byKey;
        byKey.reserve(selected.size());
        for (const auto& option : selected) {
            byKey[quoteKey(option.exchange, option.symbol)] = option;
        }

        const std::size_t batchSize =
            std::max<std::size_t>(1, restLiveQuoteBatchSize());
        for (std::size_t offset = 0; offset < selected.size(); offset += batchSize) {
            if (m_shutdown.load()) return;
            if (!m_optionChainLimiter.acquire(
                    [this] { return m_restStop || m_shutdown.load(); }))
                return;

            const std::size_t end = std::min(selected.size(), offset + batchSize);
            std::vector<zerodha::ZerodhaRest::QuoteRequest> requests;
            requests.reserve(end - offset);
            for (std::size_t i = offset; i < end; ++i) {
                requests.push_back({selected[i].exchange, selected[i].symbol});
            }

            std::vector<zerodha::ZerodhaRest::RestQuote> quotes;
            std::string error;
            if (!m_rest.quotes(
                    requests, quotes,
                    [this] { return m_restStop || m_shutdown.load(); }, &error)) {
                vc::log::warn("Zerodha option quotes failed (%s): %s",
                              target.symbol.c_str(), error.c_str());
                continue;
            }

            const std::int64_t fallbackTs = nowNs();
            for (const auto& quote : quotes) {
                const auto optionIt = byKey.find(quoteKey(quote.exchange, quote.symbol));
                if (optionIt == byKey.end()) continue;
                const Candidate& option = optionIt->second;
                vc::OptionQuoteUpdate update;
                update.contract.underlying = underlyingKey;
                update.contract.expiry =
                    selectedExpiry > 0 ? selectedExpiry : option.expiryNs;
                update.contract.strikePrice = option.strike;
                update.contract.right = option.right;
                update.timestamp = quote.timestampNs > 0
                    ? quote.timestampNs
                    : (quote.lastTradeTimeNs > 0 ? quote.lastTradeTimeNs : fallbackTs);
                if (quote.ltp > 0.0) update.ltp = quote.ltp;
                if (quote.openInterest > 0.0) update.openInterest = quote.openInterest;
                if (quote.bid > 0.0) update.bid = quote.bid;
                if (quote.ask > 0.0) update.ask = quote.ask;
                publishOptionQuote(update);
            }
        }
    });
}

// ---------------------------------------------------------------------------
// Resolution helpers
// ---------------------------------------------------------------------------

std::string ZerodhaAdapter::defaultExchange() const noexcept {
    const std::string canonical = zerodha::canonicalExchange(m_config.defaultExchange);
    return canonical.empty() ? "NSE" : canonical;
}

bool ZerodhaAdapter::catalogEmpty() const {
    std::lock_guard lock(m_mutex);
    return m_catalog.empty();
}

std::optional<ZerodhaAdapter::ResolvedInstrument> ZerodhaAdapter::resolveInstrument(
    const vc::Instrument& instrument) const {
    std::string exchange = zerodha::canonicalExchange(instrument.exchange);
    if (exchange.empty()) exchange = defaultExchange();

    std::string token = trimCopy(instrument.id);
    if (!isAllDigits(token)) token.clear();
    const std::string symbol = upperAscii(trimCopy(instrument.symbol));

    std::lock_guard lock(m_mutex);

    if (token.empty()) {
        if (symbol.empty()) return std::nullopt;
        for (const std::string_view alias : exchangeAliases(exchange)) {
            const auto it = m_resolvedBySymbol.find(quoteKey(alias, symbol));
            if (it != m_resolvedBySymbol.end()) return it->second;
        }
        const auto it = m_resolvedBySymbol.find(quoteKey(exchange, symbol));
        if (it != m_resolvedBySymbol.end()) return it->second;

        // Accept the normalized underlying name too ("NIFTY", "BANKNIFTY").
        const auto underlyingIt =
            m_underlyingByCode.find(zerodha::underlyingCode(symbol));
        if (underlyingIt != m_underlyingByCode.end() &&
            !underlyingIt->second.id.empty()) {
            ResolvedInstrument resolved;
            resolved.token = underlyingIt->second.id;
            resolved.exchange = underlyingIt->second.exchange;
            resolved.symbol = underlyingIt->second.symbol;
            resolved.isIndex = underlyingIt->second.isIndex;
            if (const auto typeIt = m_instrumentTypeByToken.find(resolved.token);
                typeIt != m_instrumentTypeByToken.end())
                resolved.instrumentType = typeIt->second;
            return resolved;
        }
        return std::nullopt;
    }

    ResolvedInstrument resolved;
    resolved.token = token;
    resolved.exchange = exchange;
    resolved.symbol = symbol;

    if (const auto instrumentIt = m_instrumentByToken.find(token);
        instrumentIt != m_instrumentByToken.end()) {
        if (resolved.symbol.empty()) resolved.symbol = instrumentIt->second.symbol;
        if (!instrumentIt->second.exchange.empty())
            resolved.exchange = instrumentIt->second.exchange;
        resolved.isIndex = instrumentIt->second.isIndex;
    }
    if (const auto typeIt = m_instrumentTypeByToken.find(token);
        typeIt != m_instrumentTypeByToken.end())
        resolved.instrumentType = typeIt->second;

    return resolved;
}

// Self-registration: the aggregate registry cannot be edited, so the adapter
// translation unit registers itself. The macro token-pastes its type argument,
// so it must be invoked where the unqualified class name is visible.
VC_REGISTER_BROKER("zerodha", ZerodhaAdapter)

} // namespace vc::brokers
