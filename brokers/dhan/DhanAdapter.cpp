#include "DhanAdapter.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <filesystem>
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

std::string lowerAscii(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const unsigned char ch : text)
        out.push_back(static_cast<char>(std::tolower(ch)));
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

std::string maskClientId(std::string_view clientId) {
    if (clientId.size() <= 4) return std::string(clientId.size(), '*');
    return std::string(clientId.substr(0, 2)) + "***" +
           std::string(clientId.substr(clientId.size() - 2));
}

bool isAllDigits(std::string_view text) noexcept {
    if (text.empty()) return false;
    for (const unsigned char ch : text) {
        if (!std::isdigit(ch)) return false;
    }
    return true;
}

bool endsWith(std::string_view text, std::string_view suffix) noexcept {
    return text.size() >= suffix.size() &&
           text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool derivativeSegment(dhan::Segment segment) noexcept {
    switch (segment) {
    case dhan::Segment::NseFno:
    case dhan::Segment::BseFno:
    case dhan::Segment::McxComm:
    case dhan::Segment::NseCurrency:
    case dhan::Segment::BseCurrency:
        return true;
    default:
        return false;
    }
}

std::span<const std::string_view> exchangeAliases(dhan::Segment segment) {
    static constexpr std::string_view kIdx[] = {"IDX_I", "INDEX", "IDX"};
    static constexpr std::string_view kNseEq[] = {"NSE_EQ", "NSE", "NSE_CM", "NSE_CASH"};
    static constexpr std::string_view kNseFno[] = {"NSE_FNO", "NFO", "NSE_FO"};
    static constexpr std::string_view kNseCur[] = {"NSE_CURRENCY", "NSE_CUR", "NSECD"};
    static constexpr std::string_view kBseEq[] = {"BSE_EQ", "BSE", "BSE_CM", "BSE_CASH"};
    static constexpr std::string_view kMcx[] = {"MCX_COMM", "MCX", "MCX_FO"};
    static constexpr std::string_view kBseCur[] = {"BSE_CURRENCY", "BSE_CUR", "BSECD"};
    static constexpr std::string_view kBseFno[] = {"BSE_FNO", "BFO", "BSE_FO"};
    switch (segment) {
    case dhan::Segment::IdxI: return kIdx;
    case dhan::Segment::NseEq: return kNseEq;
    case dhan::Segment::NseFno: return kNseFno;
    case dhan::Segment::NseCurrency: return kNseCur;
    case dhan::Segment::BseEq: return kBseEq;
    case dhan::Segment::McxComm: return kMcx;
    case dhan::Segment::BseCurrency: return kBseCur;
    case dhan::Segment::BseFno: return kBseFno;
    }
    return kNseEq;
}

struct CatalogSegment {
    const char* name;
    const char* cacheKey;
};

constexpr std::array<CatalogSegment, 8> kCatalogSegments{{
    {"IDX_I", "dhan_idx_i"},
    {"NSE_EQ", "dhan_nse_eq"},
    {"NSE_FNO", "dhan_nse_fno"},
    {"BSE_EQ", "dhan_bse_eq"},
    {"BSE_FNO", "dhan_bse_fno"},
    {"MCX_COMM", "dhan_mcx_comm"},
    {"NSE_CURRENCY", "dhan_nse_currency"},
    {"BSE_CURRENCY", "dhan_bse_currency"},
}};

} // namespace

// ---------------------------------------------------------------------------
// Lifecycle
// ---------------------------------------------------------------------------

DhanAdapter::DhanAdapter(DhanConfig config) : m_config(std::move(config)) {
    m_activeDepthLevels.store(m_config.depthMode == DhanDepthMode::Twenty ? 20 : 200);
    m_historyLimiter.setInterval(
        std::chrono::milliseconds(std::max(0, m_config.historyRequestSpacingMs)));
    m_restQuoteLimiter.setInterval(
        std::chrono::milliseconds(std::max(0, m_config.restQuoteRequestSpacingMs)));
    m_optionChainLimiter.setInterval(
        std::chrono::milliseconds(std::max(0, m_config.optionChainRequestSpacingMs)));

    dhan::DhanRest::Endpoints endpoints;
    endpoints.apiBaseUrl = m_config.apiBaseUrl;
    endpoints.authBaseUrl = m_config.authBaseUrl;
    endpoints.instrumentBaseUrl = m_config.instrumentBaseUrl;
    m_rest.setEndpoints(std::move(endpoints));
    m_rest.timeoutSeconds = m_config.restTimeoutSeconds;

    dhan::DhanRest::Credentials restCredentials;
    restCredentials.clientId = m_config.credentials.clientId;
    restCredentials.accessToken = m_config.credentials.accessToken;
    restCredentials.pin = m_config.credentials.pin;
    restCredentials.totpSecret = m_config.credentials.totpSecret;
    m_rest.setCredentials(std::move(restCredentials));

    startWorkers();
}

DhanAdapter::~DhanAdapter() {
    shutdown();
}

void DhanAdapter::startWorkers() {
    m_historyThread = std::thread([this] { historyWorker(); });
    const std::size_t restCount = std::max<std::size_t>(1, m_config.restWorkerCount);
    m_restThreads.reserve(restCount);
    for (std::size_t i = 0; i < restCount; ++i) {
        m_restThreads.emplace_back([this] { restWorker(); });
    }
}

void DhanAdapter::disconnect() noexcept {
    stopWebSocket();
    stopDepthWebSocket();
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
        m_wireToGenerations.clear();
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

void DhanAdapter::shutdown() noexcept {
    if (m_shutdown.exchange(true)) return;
    m_acceptingCallbacks.store(false);
    setDataCallbacks({});

    stopWebSocket();
    stopDepthWebSocket();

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
        m_wireToGenerations.clear();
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
    common::wipeSecret(m_config.credentials.accessToken);
    common::wipeSecret(m_config.credentials.pin);
    common::wipeSecret(m_config.credentials.totpSecret);
}

// ---------------------------------------------------------------------------
// Credentials & authentication
// ---------------------------------------------------------------------------

void DhanAdapter::setCredentials(DhanCredentials credentials) {
    std::lock_guard lock(m_credMutex);
    m_config.credentials = std::move(credentials);
    dhan::DhanRest::Credentials restCredentials;
    restCredentials.clientId = m_config.credentials.clientId;
    restCredentials.accessToken = m_config.credentials.accessToken;
    restCredentials.pin = m_config.credentials.pin;
    restCredentials.totpSecret = m_config.credentials.totpSecret;
    m_rest.setCredentials(std::move(restCredentials));
}

DhanCredentials DhanAdapter::credentials() const {
    std::lock_guard lock(m_credMutex);
    return m_config.credentials;
}

std::string DhanAdapter::lastCredentialError() const {
    std::lock_guard lock(m_credMutex);
    return m_lastCredentialError;
}

bool DhanAdapter::loadCredentials(const std::string& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        std::lock_guard lock(m_credMutex);
        m_lastCredentialError = "Could not open Dhan credentials file: " + path;
        return false;
    }
    std::string content((std::istreambuf_iterator<char>(input)),
                        std::istreambuf_iterator<char>());
    return loadCredentialsFromJson(content);
}

bool DhanAdapter::loadCredentialsFromJson(std::string_view json) {
    try {
        const auto document = nlohmann::json::parse(json.begin(), json.end());
        if (!document.is_object()) {
            std::lock_guard lock(m_credMutex);
            m_lastCredentialError = "Dhan credentials must be a JSON object.";
            return false;
        }

        DhanCredentials credentials;
        credentials.clientId = firstNonEmpty(document, {"client_id", "clientId"});
        credentials.accessToken =
            firstNonEmpty(document, {"access_token", "accessToken"});
        credentials.pin = firstNonEmpty(document, {"pin", "PIN"});
        credentials.totpSecret =
            firstNonEmpty(document, {"totp_secret", "totpSecret", "totp"});

        const std::string depthLevel = lowerAscii(firstNonEmpty(
            document, {"depth_level", "depthLevel"}));
        if (depthLevel.empty() || depthLevel == "auto")
            m_config.depthMode = DhanDepthMode::Auto;
        else if (depthLevel == "20")
            m_config.depthMode = DhanDepthMode::Twenty;
        else if (depthLevel == "200")
            m_config.depthMode = DhanDepthMode::TwoHundred;
        else {
            std::lock_guard lock(m_credMutex);
            m_lastCredentialError = "Dhan depth_level must be auto, 20 or 200.";
            return false;
        }
        m_activeDepthLevels.store(m_config.depthMode == DhanDepthMode::Twenty ? 20 : 200);

        if (credentials.clientId.empty()) {
            std::lock_guard lock(m_credMutex);
            m_lastCredentialError = "Dhan client_id is required.";
            return false;
        }
        if (credentials.accessToken.empty() &&
            (credentials.pin.empty() || credentials.totpSecret.empty())) {
            std::lock_guard lock(m_credMutex);
            m_lastCredentialError =
                "Provide a Dhan access_token, or a PIN and TOTP secret to generate one.";
            return false;
        }

        if (const std::string value = firstNonEmpty(document, {"api_base_url", "apiBaseUrl"});
            !value.empty())
            m_config.apiBaseUrl = value;
        if (const std::string value =
                firstNonEmpty(document, {"auth_base_url", "authBaseUrl"});
            !value.empty())
            m_config.authBaseUrl = value;
        if (const std::string value = firstNonEmpty(
                document, {"instrument_base_url", "instrumentBaseUrl"});
            !value.empty())
            m_config.instrumentBaseUrl = value;
        if (const std::string value = firstNonEmpty(document, {"feed_url", "feedUrl"});
            !value.empty())
            m_config.feedUrl = value;
        if (const std::string value = firstNonEmpty(document, {"twenty_depth_url", "twentyDepthUrl"});
            !value.empty())
            m_config.twentyDepthUrl = value;
        if (const std::string value = firstNonEmpty(document, {"two_hundred_depth_url", "twoHundredDepthUrl"});
            !value.empty())
            m_config.twoHundredDepthUrl = value;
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

        dhan::DhanRest::Endpoints endpoints;
        endpoints.apiBaseUrl = m_config.apiBaseUrl;
        endpoints.authBaseUrl = m_config.authBaseUrl;
        endpoints.instrumentBaseUrl = m_config.instrumentBaseUrl;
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
            std::string("Invalid Dhan credentials JSON: ") + exception.what();
        return false;
    }
}

bool DhanAdapter::connect() {
    if (m_shutdown.load()) return false;
    DhanCredentials credentials = this->credentials();
    if (credentials.clientId.empty()) {
        std::lock_guard lock(m_credMutex);
        m_lastCredentialError = "Dhan client_id is not configured.";
        return false;
    }

    if (!credentials.accessToken.empty()) {
        if (m_config.validateTokenOnConnect) {
            std::string error;
            if (!m_rest.validateProfile([this] { return m_shutdown.load(); }, &error)) {
                std::lock_guard lock(m_credMutex);
                m_lastCredentialError =
                    error.empty() ? "Dhan access token validation failed." : error;
                return false;
            }
        }
        std::lock_guard lock(m_credMutex);
        m_lastCredentialError.clear();
        vc::log::info("Dhan session ready for client %s (access token configured)",
                      maskClientId(credentials.clientId).c_str());
        return true;
    }

    std::string error;
    if (!m_rest.generateAccessToken([this] { return m_shutdown.load(); }, &error)) {
        std::lock_guard lock(m_credMutex);
        m_lastCredentialError =
            error.empty() ? "Dhan token generation failed." : error;
        return false;
    }
    const auto updated = m_rest.credentials();
    {
        std::lock_guard lock(m_credMutex);
        m_config.credentials.accessToken = updated.accessToken;
        m_lastCredentialError.clear();
    }
    vc::log::info("Dhan access token generated for client %s",
                  maskClientId(credentials.clientId).c_str());
    return true;
}

bool DhanAdapter::refreshAccessToken() {
    std::string error;
    if (m_rest.renewAccessToken([this] { return m_shutdown.load(); }, &error)) {
        const auto updated = m_rest.credentials();
        std::lock_guard lock(m_credMutex);
        m_config.credentials.accessToken = updated.accessToken;
        m_lastCredentialError.clear();
        return true;
    }
    std::lock_guard lock(m_credMutex);
    m_lastCredentialError = error.empty() ? "Dhan token renewal failed." : error;
    return false;
}

bool DhanAdapter::connectWithCredentials(std::string_view json, std::string& error) {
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

std::size_t DhanAdapter::availableLiveSubscriptionSlots() const noexcept {
    std::lock_guard lock(m_mutex);
    const std::size_t maxSlots = maxLiveSubscriptions();
    const std::size_t used = m_wireToGenerations.size();
    return used >= maxSlots ? 0 : (maxSlots - used);
}

bool DhanAdapter::hasActiveSubscriptions() const {
    std::lock_guard lock(m_mutex);
    return !m_subscriptions.empty();
}

void DhanAdapter::promotePrimaryLocked() {
    std::uint64_t latest = 0;
    for (const auto& [generation, sub] : m_subscriptions) {
        if (sub && sub->active.load() && generation > latest) latest = generation;
    }
    m_primaryGeneration.store(latest);
}

void DhanAdapter::subscribeLive(const std::string& symbol, std::uint64_t generation,
                                LiveCallback callback) {
    vc::Instrument instrument;
    instrument.symbol = symbol;
    instrument.exchange = m_config.defaultExchange;
    subscribeInternal(instrument, generation, std::move(callback));
}

void DhanAdapter::subscribeLive(const vc::Instrument& instrument,
                                std::uint64_t generation, LiveCallback callback) {
    subscribeInternal(instrument, generation, std::move(callback));
}

void DhanAdapter::subscribeInternal(const vc::Instrument& instrument,
                                    std::uint64_t generation,
                                    LiveCallback callback) {
    if (m_shutdown.load() || !callback) return;

    vc::Instrument target = instrument;
    if (target.exchange.empty()) target.exchange = m_config.defaultExchange;
    if (target.symbol.empty() && target.id.empty()) return;

    if (const auto resolved = resolveInstrument(target);
        resolved && !resolved->securityId.empty()) {
        subscribeResolved(target, *resolved, generation, std::move(callback));
        return;
    }

    // Symbol-only instruments need the public master to find their numeric
    // security id. Do that on the REST worker so subscription setup never
    // blocks the caller.
    runRestTask([this, target, generation, callback = std::move(callback)]() mutable {
        if (m_shutdown.load()) return;
        downloadInstrumentCatalog();
        const auto resolved = resolveInstrument(target);
        if (!resolved || resolved->securityId.empty()) {
            vc::log::warn("Dhan: could not resolve %s on %s",
                          target.symbol.c_str(), target.exchange.c_str());
            return;
        }
        subscribeResolved(target, *resolved, generation, std::move(callback));
    });
}

void DhanAdapter::subscribeResolved(const vc::Instrument& instrument,
                                    const ResolvedInstrument& resolved,
                                    std::uint64_t generation, LiveCallback callback) {
    if (m_shutdown.load() || !callback || resolved.securityId.empty()) return;

    removeLiveSubscription(generation);

    {
        std::lock_guard lock(m_mutex);
        const std::string wireKey = dhan::wireKey(resolved.segment, resolved.securityId);
        if (!m_wireToGenerations.contains(wireKey) &&
            m_wireToGenerations.size() >= maxLiveSubscriptions()) {
            vc::log::warn("Dhan: live subscription limit reached for %zu-level depth",
                          m_activeDepthLevels.load());
            return;
        }
    }

    auto sub = std::make_shared<Subscription>();
    sub->generation = generation;
    sub->instrument = instrument;
    if (sub->instrument.exchange.empty())
        sub->instrument.exchange = std::string(dhan::segmentName(resolved.segment));
    sub->segment = resolved.segment;
    sub->securityId = resolved.securityId;
    sub->wireKey = dhan::wireKey(resolved.segment, resolved.securityId);
    sub->callback = std::move(callback);
    sub->option = optionMetaFor(resolved);

    bool needWireSubscribe = false;
    {
        std::lock_guard lock(m_mutex);
        m_cancelledGenerations.erase(generation);
        m_subscriptions[generation] = sub;
        auto& generations = m_wireToGenerations[sub->wireKey];
        needWireSubscribe = generations.empty();
        generations.insert(generation);
        if (m_depthBooks.find(sub->wireKey) == m_depthBooks.end()) {
            auto book = std::make_shared<common::DepthBook>();
            const std::size_t depthLevels = m_activeDepthLevels.load();
            book->reserve(depthLevels, depthLevels);
            m_depthBooks.emplace(sub->wireKey, std::move(book));
        }
        promotePrimaryLocked();
    }

    ensureWebSocket();
    ensureDepthWebSocket();
    if (needWireSubscribe) sendSubscription(resolved.segment, resolved.securityId, true);
}

void DhanAdapter::unsubscribe(std::uint64_t generation) noexcept {
    removeLiveSubscription(generation);
}

void DhanAdapter::removeLiveSubscription(std::uint64_t generation) noexcept {
    std::string wireToUnsubscribe;
    dhan::Segment segmentToUnsubscribe = dhan::Segment::NseEq;
    std::string securityIdToUnsubscribe;
    bool emptyAfterRemove = false;
    {
        std::lock_guard lock(m_mutex);
        m_cancelledGenerations.insert(generation);
        const auto it = m_subscriptions.find(generation);
        if (it == m_subscriptions.end()) return;
        const std::string wireKey =
            it->second ? it->second->wireKey : std::string{};
        if (it->second) {
            it->second->active.store(false);
            it->second->callback = {};
        }
        m_subscriptions.erase(it);

        if (!wireKey.empty()) {
            auto wireIt = m_wireToGenerations.find(wireKey);
            if (wireIt != m_wireToGenerations.end()) {
                wireIt->second.erase(generation);
                if (wireIt->second.empty()) {
                    m_wireToGenerations.erase(wireIt);
                    m_depthBooks.erase(wireKey);
                    m_optionMetaByWire.erase(wireKey);
                    wireToUnsubscribe = wireKey;
                }
            }
        }
        promotePrimaryLocked();
        emptyAfterRemove = m_subscriptions.empty();
    }

    if (!wireToUnsubscribe.empty()) {
        const auto colon = wireToUnsubscribe.find(':');
        if (colon != std::string::npos) {
            int code = 0;
            std::from_chars(wireToUnsubscribe.data(),
                            wireToUnsubscribe.data() + colon, code);
            if (const auto segment =
                    dhan::segmentFromCode(static_cast<std::uint8_t>(code))) {
                segmentToUnsubscribe = *segment;
                securityIdToUnsubscribe = wireToUnsubscribe.substr(colon + 1);
            }
        }
        if (m_wsStarted.load() && !securityIdToUnsubscribe.empty())
            sendSubscription(segmentToUnsubscribe, securityIdToUnsubscribe, false);
    }
    // Stopping the transport joins its callback thread, so never do it from
    // inside a feed callback. Queue the teardown on the REST worker instead.
    if (emptyAfterRemove) {
        runRestTask([this] {
            if (!hasActiveSubscriptions()) {
                stopWebSocket();
                stopDepthWebSocket();
            } else {
                stopDepthWebSocket();
                ensureDepthWebSocket();
            }
        });
    } else if (!wireToUnsubscribe.empty()) {
        runRestTask([this] {
            stopDepthWebSocket();
            ensureDepthWebSocket();
        });
    }
}

std::vector<std::string> DhanAdapter::buildSubscribePayloads() const {
    std::vector<std::string> payloads;
    std::vector<std::pair<dhan::Segment, std::string>> chunk;
    chunk.reserve(dhan::kMaxInstrumentsPerMessage);

    const auto flush = [&] {
        if (chunk.empty()) return;
        payloads.push_back(dhan::subscribeMessage(chunk, true, true));
        chunk.clear();
    };

    std::lock_guard lock(m_mutex);
    for (const auto& [wireKey, generations] : m_wireToGenerations) {
        if (generations.empty()) continue;
        const auto colon = wireKey.find(':');
        if (colon == std::string::npos) continue;
        int code = 0;
        std::from_chars(wireKey.data(), wireKey.data() + colon, code);
        const auto segment = dhan::segmentFromCode(static_cast<std::uint8_t>(code));
        if (!segment) continue;
        chunk.emplace_back(*segment, wireKey.substr(colon + 1));
        if (chunk.size() >= dhan::kMaxInstrumentsPerMessage) flush();
    }
    flush();
    return payloads;
}

std::vector<std::string> DhanAdapter::buildFullDepthSubscribePayloads() const {
    std::vector<std::string> payloads;
    std::vector<std::pair<dhan::Segment, std::string>> chunk;
    const std::size_t limit = m_activeDepthLevels.load() >= 200 ? 1 : 50;
    chunk.reserve(limit);
    const auto flush = [&] {
        if (chunk.empty()) return;
        const std::string payload = dhan::fullDepthSubscribeMessage(
            chunk, m_activeDepthLevels.load());
        if (!payload.empty()) payloads.push_back(payload);
        chunk.clear();
    };
    std::lock_guard lock(m_mutex);
    for (const auto& [wireKey, generations] : m_wireToGenerations) {
        if (generations.empty()) continue;
        const auto colon = wireKey.find(':');
        if (colon == std::string::npos) continue;
        int code = 0;
        std::from_chars(wireKey.data(), wireKey.data() + colon, code);
        const auto segment = dhan::segmentFromCode(static_cast<std::uint8_t>(code));
        if (!segment || (*segment != dhan::Segment::NseEq &&
                         *segment != dhan::Segment::NseFno)) continue;
        chunk.emplace_back(*segment, wireKey.substr(colon + 1));
        if (chunk.size() >= limit) flush();
        if (m_activeDepthLevels.load() >= 200) break;
    }
    flush();
    return payloads;
}

void DhanAdapter::sendSubscription(dhan::Segment segment,
                                   const std::string& securityId, bool subscribe) {
    if (!m_wsStarted.load() || securityId.empty()) return;
    const std::array<std::pair<dhan::Segment, std::string>, 1> list{{
        {segment, securityId},
    }};
    m_ws.send(dhan::subscribeMessage(list, subscribe, true));
}

void DhanAdapter::ensureWebSocket() {
    if (m_shutdown.load()) return;
    std::lock_guard lock(m_wsMutex);
    if (m_wsStarted.load()) return;

    const auto credentials = m_rest.credentials();
    if (credentials.accessToken.empty()) {
        vc::log::warn("Dhan: no access token; live feed stays disconnected");
        return;
    }

    std::string url = m_config.feedUrl;
    url += url.find('?') == std::string::npos ? "?" : "&";
    url += "version=2&token=";
    url += dhan::urlEncode(credentials.accessToken);
    url += "&clientId=";
    url += dhan::urlEncode(credentials.clientId);
    url += "&authType=2";

    dhan::DhanWebSocket::Options options;
    options.url = url;
    // Dhan's control channel expects JSON request frames only; do not send
    // text heartbeats.
    options.heartbeatSeconds = 0;
    options.connectTimeoutSeconds = m_config.webSocketConnectTimeoutSeconds;
    options.reconnectInitialMs = m_config.reconnectInitialMs;
    options.reconnectMaxMs = m_config.reconnectMaxMs;
    options.tlsVerifyPeer = m_config.webSocketTlsVerifyPeer;
    options.tlsCaPath = m_config.webSocketTlsCaPath;
    options.resubscribe = [this] { return buildSubscribePayloads(); };

    dhan::DhanWebSocket::Callbacks callbacks;
    callbacks.onBinary = [this](std::span<const std::byte> data) { onWsBinary(data); };
    callbacks.onText = [this](std::string_view text) { onWsText(text); };
    callbacks.onError = [](std::string_view message) {
        vc::log::warn("Dhan WebSocket error: %.*s",
                      static_cast<int>(message.size()), message.data());
    };
    callbacks.onClose = [] {};

    m_ws.setOptions(std::move(options));
    m_ws.setCallbacks(std::move(callbacks));
    if (m_ws.start()) m_wsStarted.store(true);
}

void DhanAdapter::ensureDepthWebSocket() {
    if (m_shutdown.load() || !hasActiveSubscriptions()) return;
    std::lock_guard lock(m_depthWsMutex);
    if (m_depthWsStarted.load()) return;
    const auto credentials = m_rest.credentials();
    if (credentials.accessToken.empty()) return;
    const bool full = m_activeDepthLevels.load() >= 200;
    std::string url = full ? m_config.twoHundredDepthUrl : m_config.twentyDepthUrl;
    url += url.find('?') == std::string::npos ? "?" : "&";
    url += "token=" + dhan::urlEncode(credentials.accessToken);
    url += "&clientId=" + dhan::urlEncode(credentials.clientId);
    url += "&authType=2";
    dhan::DhanWebSocket::Options options;
    options.url = std::move(url);
    options.heartbeatSeconds = 0;
    options.connectTimeoutSeconds = m_config.webSocketConnectTimeoutSeconds;
    options.reconnectInitialMs = m_config.reconnectInitialMs;
    options.reconnectMaxMs = m_config.reconnectMaxMs;
    options.tlsVerifyPeer = m_config.webSocketTlsVerifyPeer;
    options.tlsCaPath = m_config.webSocketTlsCaPath;
    options.resubscribe = [this] { return buildFullDepthSubscribePayloads(); };
    dhan::DhanWebSocket::Callbacks callbacks;
    callbacks.onBinary = [this](std::span<const std::byte> data) { onDepthWsBinary(data); };
    callbacks.onError = [](std::string_view message) {
        vc::log::warn("Dhan full-depth WebSocket error: %.*s",
                      static_cast<int>(message.size()), message.data());
    };
    m_depthWs.setOptions(std::move(options));
    m_depthWs.setCallbacks(std::move(callbacks));
    if (m_depthWs.start()) m_depthWsStarted.store(true);
}

void DhanAdapter::stopDepthWebSocket() {
    std::lock_guard lock(m_depthWsMutex);
    if (!m_depthWsStarted.exchange(false)) return;
    m_depthWs.stop();
}

void DhanAdapter::onDepthWsBinary(std::span<const std::byte> data) {
    if (m_shutdown.load() || !m_acceptingCallbacks.load()) return;
    std::vector<dhan::FullDepthUpdate> updates;
    if (!dhan::decodeFullDepthFrame(data, m_activeDepthLevels.load(), updates)) {
        vc::log::warn("Dhan: dropped malformed full-depth frame (%zu bytes)", data.size());
        return;
    }
    for (const auto& update : updates) handleFullDepthUpdate(update);
}

void DhanAdapter::handleFullDepthUpdate(const dhan::FullDepthUpdate& update) {
    if (update.code == 50) {
        if (update.errorCode == 806 && m_config.depthMode == DhanDepthMode::Auto &&
            m_activeDepthLevels.load() >= 200 &&
            !m_autoDepthFallbackAttempted.exchange(true)) {
            vc::log::info("Dhan 200-level feed unavailable; retrying with 20-level depth");
            runRestTask([this] {
                stopDepthWebSocket();
                m_activeDepthLevels.store(20);
                ensureDepthWebSocket();
            });
        } else {
            vc::log::warn("Dhan full-depth feed disconnect (code %u)", update.errorCode);
        }
        return;
    }
    if ((update.code != 41 && update.code != 51) || update.levels.empty()) return;
    const auto segment = dhan::segmentFromCode(update.segmentCode);
    if (!segment) return;
    const std::string key = dhan::wireKey(*segment, std::to_string(update.securityId));
    std::shared_ptr<common::DepthBook> book;
    bool isPrimary = false;
    {
        std::lock_guard lock(m_mutex);
        const auto wire = m_wireToGenerations.find(key);
        if (wire == m_wireToGenerations.end()) return;
        const auto found = m_depthBooks.find(key);
        if (found == m_depthBooks.end()) return;
        book = found->second;
        const std::uint64_t primary = m_primaryGeneration.load();
        const auto primarySub = m_subscriptions.find(primary);
        isPrimary = primarySub != m_subscriptions.end() &&
                    primarySub->second && primarySub->second->wireKey == key;
    }
    const auto side = update.code == 41 ? common::DepthBook::Side::Bid
                                         : common::DepthBook::Side::Ask;
    book->replaceSide(side, update.levels);
    if (isPrimary) publishDepth(book->levels());
}

void DhanAdapter::stopWebSocket() {
    std::lock_guard lock(m_wsMutex);
    if (!m_wsStarted.exchange(false)) return;
    m_ws.stop();
}

void DhanAdapter::onWsBinary(std::span<const std::byte> data) {
    if (m_shutdown.load() || !m_acceptingCallbacks.load()) return;
    if (!dhan::decodePackets(data, &DhanAdapter::packetVisitor, this)) {
        vc::log::warn("Dhan: dropped malformed feed frame (%zu bytes)", data.size());
    }
}

void DhanAdapter::onWsText(std::string_view text) {
    if (text.empty()) return;
    try {
        const auto document = nlohmann::json::parse(text.begin(), text.end());
        if (!document.is_object()) return;
        if (document.contains("errorCode") || document.contains("errorMessage")) {
            vc::log::warn("Dhan feed control error: %s",
                          common::text(document, "errorMessage").c_str());
        }
    } catch (...) {
        // Ignore non-JSON control text.
    }
}

bool DhanAdapter::packetVisitor(void* context, const dhan::FeedPacket& packet) {
    auto* self = static_cast<DhanAdapter*>(context);
    if (!self || self->m_shutdown.load()) return false;
    self->handlePacket(packet);
    return true;
}

void DhanAdapter::handlePacket(const dhan::FeedPacket& packet) {
    if (packet.code == 50) {
        vc::log::warn("Dhan feed disconnect packet (code %u)",
                      static_cast<unsigned>(packet.disconnectCode));
        return;
    }

    const auto segment = dhan::segmentFromCode(packet.segmentCode);
    if (!segment) return;

    m_feedKeyScratch = dhan::wireKey(*segment, std::to_string(packet.securityId));
    m_matchingSubscriptions.clear();
    m_matchingDepthBook.reset();

    bool isPrimary = false;
    {
        std::lock_guard lock(m_mutex);
        const auto wireIt = m_wireToGenerations.find(m_feedKeyScratch);
        if (wireIt == m_wireToGenerations.end()) return;
        const auto bookIt = m_depthBooks.find(m_feedKeyScratch);
        if (bookIt != m_depthBooks.end()) m_matchingDepthBook = bookIt->second;
        const std::uint64_t primary = m_primaryGeneration.load();
        for (const std::uint64_t generation : wireIt->second) {
            const auto subIt = m_subscriptions.find(generation);
            if (subIt != m_subscriptions.end() && subIt->second &&
                subIt->second->active.load()) {
                m_matchingSubscriptions.push_back(subIt->second);
                if (generation == primary) isPrimary = true;
            }
        }
    }
    if (m_matchingSubscriptions.empty()) return;

    if (packet.code == 6 && packet.previousClose > 0.0) {
        for (const auto& sub : m_matchingSubscriptions) sub->previousClose = packet.previousClose;
        return;
    }

    const std::int64_t packetTsNs = packet.lastTradeTime > 0
        ? dhan::epochSecondsToNs(packet.lastTradeTime)
        : nowNs();

    // Full depth arrives on its dedicated 20/200-level socket for NSE cash and
    // F&O. Keep standard five-level depth on the remaining Dhan segments.
    if (packet.depthLevels > 0 && m_matchingDepthBook &&
        *segment != dhan::Segment::NseEq && *segment != dhan::Segment::NseFno) {
        dhan::applyDepth(*m_matchingDepthBook, packet);
        if (isPrimary) publishDepth(m_matchingDepthBook->levels());
    }

    double bestBid = 0.0;
    double bestAsk = 0.0;
    if (m_matchingDepthBook) {
        const auto bids = m_matchingDepthBook->bids();
        const auto asks = m_matchingDepthBook->asks();
        if (!bids.empty()) bestBid = bids.front().price;
        if (!asks.empty()) bestAsk = asks.front().price;
    }

    const bool hasLtp =
        packet.ltp > 0.0 && (packet.code == 1 || packet.code == 2 ||
                             packet.code == 4 || packet.code == 8);

    for (const auto& sub : m_matchingSubscriptions) {
        if (!sub->option) continue;
        vc::OptionQuoteUpdate update;
        update.contract.underlying = sub->option->underlyingKey;
        update.contract.expiry = sub->option->expiryNs;
        update.contract.strikePrice = sub->option->strike;
        update.contract.right = sub->option->right;
        update.timestamp = packetTsNs;
        if (hasLtp) update.ltp = packet.ltp;
        if (packet.code == 5 || packet.code == 8)
            update.openInterest = static_cast<double>(packet.openInterest);
        if (bestBid > 0.0) update.bid = bestBid;
        if (bestAsk > 0.0) update.ask = bestAsk;
        publishOptionQuote(update);
        break;
    }

    if (!hasLtp) return;

    vc::Tick tick;
    tick.timestamp = packetTsNs;
    tick.price = packet.ltp;
    tick.quantity = static_cast<double>(packet.lastTradeQuantity);
    if (bestBid > 0.0) tick.bid = bestBid;
    if (bestAsk > 0.0) tick.ask = bestAsk;
    if (packet.close > 0.0) tick.previousClose = packet.close;
    else if (packet.previousClose > 0.0) tick.previousClose = packet.previousClose;

    bool optionTradeChanged = false;
    std::shared_ptr<Subscription> optionSub;
    for (const auto& sub : m_matchingSubscriptions) {
        const bool changed = !sub->hasLastQuote || sub->lastPrice != tick.price ||
                             sub->lastVolume != static_cast<double>(packet.volume) ||
                             sub->lastQuantity != tick.quantity ||
                             sub->lastTimestampNs != tick.timestamp;
        if (!changed) continue;
        sub->hasLastQuote = true;
        sub->lastPrice = tick.price;
        sub->lastVolume = static_cast<double>(packet.volume);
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

void DhanAdapter::emitTick(const std::shared_ptr<Subscription>& subscription,
                           const vc::Tick& tick) {
    if (!subscription || !subscription->active.load() ||
        !m_acceptingCallbacks.load())
        return;
    if (cancelled(subscription->generation)) return;
    if (subscription->callback)
        subscription->callback(subscription->generation, tick);
}

void DhanAdapter::publishDepth(std::span<const vc::MarketDepthLevel> levels) {
    if (!m_acceptingCallbacks.load() || m_shutdown.load()) return;
    publishMarketDepth(levels);
}

// ---------------------------------------------------------------------------
// History
// ---------------------------------------------------------------------------

void DhanAdapter::requestHistory(const vc::MarketHistoryRequest& request,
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

bool DhanAdapter::cancelled(std::uint64_t generation) const {
    std::lock_guard lock(m_mutex);
    if (m_cancelledGenerations.contains(generation)) return true;
    const auto it = m_subscriptions.find(generation);
    if (it != m_subscriptions.end() && it->second && !it->second->active.load())
        return true;
    return false;
}

void DhanAdapter::finishHistory(std::uint64_t generation) noexcept {
    std::lock_guard lock(m_mutex);
    const auto it = m_pendingHistory.find(generation);
    if (it == m_pendingHistory.end()) return;
    if (it->second <= 1) m_pendingHistory.erase(it);
    else --it->second;
}

void DhanAdapter::historyWorker() {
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

bool DhanAdapter::throttleHistory(std::uint64_t generation) {
    return m_historyLimiter.acquire([this, generation] {
        return m_shutdown.load() || cancelled(generation);
    });
}

void DhanAdapter::runHistory(HistoryJob job) {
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
    const auto resolution = dhan::chooseResolution(tfSeconds);
    if (!resolution) {
        vc::MarketHistory empty;
        empty.success = false;
        deliver(std::move(empty));
        return;
    }

    vc::Instrument instrument = job.request.instrument;
    if (instrument.symbol.empty()) instrument.symbol = job.request.symbol;
    if (instrument.exchange.empty()) instrument.exchange = m_config.defaultExchange;

    if (m_catalog.empty()) downloadInstrumentCatalog();
    auto resolved = resolveInstrument(instrument);
    if (!resolved || resolved->securityId.empty()) {
        vc::log::warn("Dhan history: could not resolve %s on %s",
                      instrument.symbol.c_str(), instrument.exchange.c_str());
        vc::MarketHistory empty;
        empty.success = false;
        deliver(std::move(empty));
        return;
    }
    if (resolved->instrumentType.empty())
        resolved->instrumentType = instrumentTypeFor(resolved->segment, instrument);

    const std::int64_t toNs = nowNs();
    std::int64_t fromNs = 0;
    if (job.request.afterTime) {
        fromNs = *job.request.afterTime;
    } else {
        // Default to one endpoint window per resolution (89 days intraday,
        // a decade of daily bars). The chunker still splits longer explicit
        // requests, so a host can ask for the provider's full history.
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
                                 return candle.openTime < fromNs || candle.openTime > toNs;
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

bool DhanAdapter::fetchCandlesChunked(const ResolvedInstrument& resolved,
                                      const dhan::Resolution& resolution,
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

        dhan::DhanRest::HistoryRequest request;
        request.securityId = resolved.securityId;
        request.segment = resolved.segment;
        request.instrumentType =
            resolved.instrumentType.empty() ? "EQUITY" : resolved.instrumentType;
        request.intraday = resolution.intraday;
        request.intervalMinutes = std::max(1, resolution.intervalMinutes);
        request.fromDate = dhan::formatDateIst(range.beginNs);
        request.toDate =
            dhan::formatDateIst(range.endNs + kSecondsPerDay * kNsPerSecond);
        request.openInterest = derivativeSegment(resolved.segment);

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
                vc::log::warn("Dhan history chunk retry (%s %s): %s",
                              resolved.securityId.c_str(), request.fromDate.c_str(),
                              error.c_str());
            }
        }
        if (!ok) {
            vc::log::warn("Dhan history chunk failed (%s %s): %s",
                          resolved.securityId.c_str(), request.fromDate.c_str(),
                          error.c_str());
            return false;
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// REST worker & quotes
// ---------------------------------------------------------------------------

void DhanAdapter::restWorker() {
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

void DhanAdapter::runRestTask(std::function<void()> task) {
    if (m_shutdown.load() || !task) return;
    {
        std::lock_guard lock(m_restMutex);
        if (m_restStop) return;
        m_restQueue.push_back(std::move(task));
    }
    m_restCv.notify_one();
}

void DhanAdapter::requestRestLiveQuotes(std::vector<vc::Instrument> instruments,
                                        RestLiveQuotesCallback callback) {
    if (!callback) return;
    if (m_shutdown.load() || instruments.empty()) {
        callback({});
        return;
    }

    runRestTask([this, instruments = std::move(instruments),
                 callback = std::move(callback)]() mutable {
        if (m_catalog.empty()) downloadInstrumentCatalog();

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
            std::vector<dhan::DhanRest::QuoteRequest> requests;
            std::unordered_map<std::string, vc::Instrument> byWire;
            requests.reserve(end - offset);
            byWire.reserve(end - offset);

            for (std::size_t i = offset; i < end; ++i) {
                const auto resolved = resolveInstrument(instruments[i]);
                if (!resolved || resolved->securityId.empty()) continue;
                const std::string wire =
                    dhan::wireKey(resolved->segment, resolved->securityId);
                if (byWire.emplace(wire, instruments[i]).second) {
                    requests.push_back({resolved->segment, resolved->securityId});
                }
            }
            if (requests.empty()) continue;

            std::vector<dhan::DhanRest::RestQuote> quotes;
            std::string error;
            if (!m_rest.quotes(
                    requests, quotes,
                    [this] { return m_restStop || m_shutdown.load(); }, &error)) {
                vc::log::warn("Dhan REST quotes failed: %s", error.c_str());
                continue;
            }

            const std::int64_t fallbackTs = nowNs();
            for (const auto& quote : quotes) {
                const auto instrumentIt =
                    byWire.find(dhan::wireKey(quote.segment, quote.securityId));
                if (instrumentIt == byWire.end()) continue;
                RestLiveQuote item;
                item.instrument = instrumentIt->second;
                item.tick.timestamp =
                    quote.lastTradeTimeNs > 0 ? quote.lastTradeTimeNs : fallbackTs;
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

std::size_t DhanAdapter::refreshInstrumentCatalog() {
    return downloadInstrumentCatalog();
}

std::vector<vc::Instrument> DhanAdapter::instruments() const {
    std::lock_guard lock(m_mutex);
    std::vector<vc::Instrument> out;
    out.reserve(m_catalog.size());
    for (const auto& record : m_catalog) out.push_back(record.instrument);
    return out;
}

std::vector<vc::Instrument> DhanAdapter::chartInstruments() {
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

std::optional<vc::Instrument> DhanAdapter::lookupInstrument(
    const std::string& exchange, const std::string& symbol) {
    if (m_catalog.empty()) downloadInstrumentCatalog();
    const auto segment = resolveSegment(exchange);
    if (!segment) return std::nullopt;

    const std::string target = trimCopy(symbol);
    if (target.empty()) return std::nullopt;

    std::lock_guard lock(m_mutex);
    for (const std::string_view alias : exchangeAliases(*segment)) {
        const auto it = m_resolvedBySymbol.find(std::string(alias) + ":" + target);
        if (it != m_resolvedBySymbol.end()) {
            const std::string wire =
                dhan::wireKey(it->second.segment, it->second.securityId);
            for (const auto& record : m_catalog) {
                if (record.instrument.id == it->second.securityId &&
                    dhan::wireKey(record.segment, record.instrument.id) == wire)
                    return record.instrument;
            }
        }
    }
    const std::string upper = upperAscii(target);
    for (const std::string_view alias : exchangeAliases(*segment)) {
        const auto it = m_resolvedBySymbol.find(std::string(alias) + ":" + upper);
        if (it != m_resolvedBySymbol.end()) {
            const std::string wire =
                dhan::wireKey(it->second.segment, it->second.securityId);
            for (const auto& record : m_catalog) {
                if (record.instrument.id == it->second.securityId &&
                    dhan::wireKey(record.segment, record.instrument.id) == wire)
                    return record.instrument;
            }
        }
    }
    return std::nullopt;
}

std::size_t DhanAdapter::downloadInstrumentCatalog() {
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

    std::vector<dhan::InstrumentRecord> parsed;
    for (const auto& segment : kCatalogSegments) {
        if (m_shutdown.load()) break;
        std::string csv;
        if (auto cached = BrokerInstrumentMasterCache::loadFresh(segment.cacheKey)) {
            csv = std::move(*cached);
        } else {
            const auto response = m_rest.downloadInstrumentSegment(
                segment.name, [this] { return m_shutdown.load(); },
                m_config.masterTimeoutSeconds);
            if (response.ok() && !response.body.empty()) {
                (void)BrokerInstrumentMasterCache::store(segment.cacheKey,
                                                         response.body);
                csv = response.body;
            } else if (auto stale =
                           BrokerInstrumentMasterCache::loadMostRecent(segment.cacheKey)) {
                csv = std::move(*stale);
            }
        }
        if (!csv.empty()) (void)dhan::parseInstrumentCsv(csv, parsed);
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
    vc::log::info("Dhan instrument catalog loaded: %zu records", count);
    return count;
}

void DhanAdapter::rebuildCatalogIndexes() {
    m_optionMetaByWire.clear();
    m_underlyingByCode.clear();
    m_resolvedBySymbol.clear();
    m_instrumentTypeByWire.clear();
    m_instrumentTypeBySymbol.clear();

    std::unordered_set<std::string> optionUnderlyings;
    for (const auto& record : m_catalog) {
        if (record.isOption && !record.underlyingCode.empty())
            optionUnderlyings.insert(record.underlyingCode);
    }

    for (auto& record : m_catalog) {
        const std::string wire =
            dhan::wireKey(record.segment, record.instrument.id);
        m_instrumentTypeByWire[wire] = record.instrumentType;
        const std::string symbolKey =
            record.instrument.exchange + ":" + record.instrument.symbol;
        m_instrumentTypeBySymbol[symbolKey] = record.instrumentType;

        ResolvedInstrument resolved;
        resolved.segment = record.segment;
        resolved.securityId = record.instrument.id;
        resolved.instrumentType = record.instrumentType;
        for (const std::string_view alias : exchangeAliases(record.segment)) {
            m_resolvedBySymbol[std::string(alias) + ":" + record.instrument.symbol] =
                resolved;
        }
        m_resolvedBySymbol[symbolKey] = resolved;

        if (!record.isOption && !record.isFuture) {
            if (optionUnderlyings.contains(record.underlyingCode))
                record.instrument.supportsOptions = true;
            if (!record.underlyingCode.empty()) {
                m_underlyingByCode.try_emplace(record.underlyingCode,
                                               record.instrument);
            }
        }
    }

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
        m_optionMetaByWire[dhan::wireKey(record.segment, record.instrument.id)] =
            std::move(meta);
    }
}

std::shared_ptr<const DhanAdapter::OptionMeta> DhanAdapter::optionMetaFor(
    const ResolvedInstrument& resolved) const {
    std::lock_guard lock(m_mutex);
    const auto it = m_optionMetaByWire.find(
        dhan::wireKey(resolved.segment, resolved.securityId));
    return it != m_optionMetaByWire.end() ? it->second : nullptr;
}

void DhanAdapter::requestOptionInstruments(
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
            const std::string code = dhan::underlyingCode(underlying.symbol);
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

void DhanAdapter::requestOptionGreeks(const vc::Instrument& underlying,
                                      vc::TimestampNs expiry) {
    if (m_shutdown.load()) return;

    vc::Instrument target = underlying;
    if (target.exchange.empty()) target.exchange = m_config.defaultExchange;

    runRestTask([this, target, expiry] {
        if (m_catalog.empty()) downloadInstrumentCatalog();
        const auto resolved = resolveInstrument(target);
        if (!resolved || resolved->securityId.empty()) {
            vc::log::warn("Dhan option chain: could not resolve %s",
                          target.symbol.c_str());
            return;
        }
        if (!m_optionChainLimiter.acquire(
                [this] { return m_restStop || m_shutdown.load(); }))
            return;

        const std::string expiryDate = dhan::formatDateUtc(expiry);
        std::vector<dhan::DhanRest::OptionChainEntry> entries;
        double spot = 0.0;
        std::string error;
        if (!m_rest.optionChain(
                resolved->securityId, resolved->segment, expiryDate, entries, spot,
                [this] { return m_restStop || m_shutdown.load(); }, &error)) {
            vc::log::warn("Dhan option chain request failed (%s): %s",
                          target.symbol.c_str(), error.c_str());
            return;
        }

        const std::int64_t timestamp = nowNs();
        const std::string underlyingKey = target.cacheKey();
        for (const auto& entry : entries) {
            if (m_shutdown.load()) return;
            vc::OptionQuoteUpdate update;
            update.contract.underlying = underlyingKey;
            update.contract.expiry = expiry;
            update.contract.strikePrice = entry.strike;
            update.contract.right = entry.right;
            update.timestamp = timestamp;
            if (entry.ltp > 0.0) update.ltp = entry.ltp;
            if (entry.openInterest > 0.0) update.openInterest = entry.openInterest;
            if (entry.oiChange != 0.0) update.oiChange = entry.oiChange;
            if (entry.impliedVolatility > 0.0)
                update.impliedVolatility = entry.impliedVolatility;
            if (entry.bid > 0.0) update.bid = entry.bid;
            if (entry.ask > 0.0) update.ask = entry.ask;
            if (entry.hasDelta) update.delta = entry.delta;
            if (entry.hasGamma) update.gamma = entry.gamma;
            if (entry.hasTheta) update.theta = entry.theta;
            if (entry.hasVega) update.vega = entry.vega;
            if (entry.hasRho) update.rho = entry.rho;
            publishOptionQuote(update);
        }
        (void)spot;
    });
}

// ---------------------------------------------------------------------------
// Resolution helpers
// ---------------------------------------------------------------------------

dhan::Segment DhanAdapter::defaultSegment() const noexcept {
    if (const auto segment = dhan::parseSegment(m_config.defaultExchange))
        return *segment;
    return dhan::Segment::NseEq;
}

std::optional<dhan::Segment> DhanAdapter::resolveSegment(
    std::string_view exchange) const noexcept {
    if (exchange.empty()) return defaultSegment();
    return dhan::parseSegment(exchange);
}

std::optional<DhanAdapter::ResolvedInstrument> DhanAdapter::resolveInstrument(
    const vc::Instrument& instrument) const {
    const auto segment = resolveSegment(instrument.exchange);
    if (!segment) return std::nullopt;

    ResolvedInstrument resolved;
    resolved.segment = *segment;

    std::string securityId = trimCopy(instrument.id);
    if (!securityId.empty() && !isAllDigits(securityId)) securityId.clear();

    std::lock_guard lock(m_mutex);
    if (!securityId.empty()) {
        resolved.securityId = std::move(securityId);
        const auto typeIt = m_instrumentTypeByWire.find(
            dhan::wireKey(resolved.segment, resolved.securityId));
        if (typeIt != m_instrumentTypeByWire.end())
            resolved.instrumentType = typeIt->second;
        if (resolved.instrumentType.empty())
            resolved.instrumentType = instrumentTypeFor(resolved.segment, instrument);
        return resolved;
    }

    if (instrument.symbol.empty()) return std::nullopt;
    const std::string symbol = trimCopy(instrument.symbol);
    for (const std::string_view alias : exchangeAliases(*segment)) {
        const auto it = m_resolvedBySymbol.find(std::string(alias) + ":" + symbol);
        if (it != m_resolvedBySymbol.end()) return it->second;
    }
    const std::string upper = upperAscii(symbol);
    if (upper != symbol) {
        for (const std::string_view alias : exchangeAliases(*segment)) {
            const auto it =
                m_resolvedBySymbol.find(std::string(alias) + ":" + upper);
            if (it != m_resolvedBySymbol.end()) return it->second;
        }
    }
    return std::nullopt;
}

std::string DhanAdapter::instrumentTypeFor(dhan::Segment segment,
                                           const vc::Instrument& instrument) const {
    if (segment == dhan::Segment::IdxI) return "INDEX";
    if (segment == dhan::Segment::NseEq || segment == dhan::Segment::BseEq)
        return "EQUITY";

    const std::string symbol = upperAscii(instrument.symbol);
    const bool option = endsWith(symbol, "CE") || endsWith(symbol, "PE");

    if (segment == dhan::Segment::NseFno || segment == dhan::Segment::BseFno) {
        const std::string code = dhan::underlyingCode(instrument.symbol);
        const bool index = instrument.isIndex || code == "NIFTY" ||
                           code == "BANKNIFTY" || code == "SENSEX" ||
                           code == "FINNIFTY" || code == "MIDCPNIFTY" ||
                           code == "NIFTYNXT50";
        if (option) return index ? "OPTIDX" : "OPTSTK";
        return index ? "FUTIDX" : "FUTSTK";
    }
    if (segment == dhan::Segment::McxComm)
        return option ? "OPTFUT" : "FUTCOM";
    if (segment == dhan::Segment::NseCurrency ||
        segment == dhan::Segment::BseCurrency)
        return option ? "OPTCUR" : "FUTCUR";
    return "EQUITY";
}

// Self-registration: the aggregate registry cannot be edited, so the adapter
// translation unit registers itself. The macro token-pastes its type argument,
// so it must be invoked where the unqualified class name is visible.
VC_REGISTER_BROKER("dhan", DhanAdapter)

} // namespace vc::brokers
