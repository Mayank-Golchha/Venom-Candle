#include "GrowwAdapter.h"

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
constexpr std::string_view kCatalogCacheKey = "groww_instruments";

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

} // namespace

// ---------------------------------------------------------------------------
// Lifecycle
// ---------------------------------------------------------------------------

GrowwAdapter::GrowwAdapter(GrowwConfig config) : m_config(std::move(config)) {
    m_historyLimiter.setInterval(
        std::chrono::milliseconds(std::max(0, m_config.historyRequestSpacingMs)));
    m_restQuoteLimiter.setInterval(
        std::chrono::milliseconds(std::max(0, m_config.restQuoteRequestSpacingMs)));
    m_optionChainLimiter.setInterval(
        std::chrono::milliseconds(std::max(0, m_config.optionChainRequestSpacingMs)));

    groww::GrowwRest::Endpoints endpoints;
    endpoints.apiBaseUrl = m_config.apiBaseUrl;
    endpoints.instrumentsUrl = m_config.instrumentsUrl;
    endpoints.loginUrl = m_config.loginUrl;
    m_rest.setEndpoints(std::move(endpoints));
    m_rest.timeoutSeconds = m_config.restTimeoutSeconds;

    groww::GrowwRest::Credentials restCredentials;
    restCredentials.apiKey = m_config.credentials.apiKey;
    restCredentials.apiSecret = m_config.credentials.apiSecret;
    restCredentials.accessToken = m_config.credentials.accessToken;
    restCredentials.totpSecret = m_config.credentials.totpSecret;
    restCredentials.userId = m_config.credentials.userId;
    m_rest.setCredentials(std::move(restCredentials));

    startWorkers();
}

GrowwAdapter::~GrowwAdapter() {
    shutdown();
}

void GrowwAdapter::startWorkers() {
    m_historyThread = std::thread([this] { historyWorker(); });
    const std::size_t restCount = std::max<std::size_t>(1, m_config.restWorkerCount);
    m_restThreads.reserve(restCount);
    for (std::size_t i = 0; i < restCount; ++i) {
        m_restThreads.emplace_back([this] { restWorker(); });
    }
    m_liveThread = std::thread([this] { liveWorker(); });
}

void GrowwAdapter::disconnect() noexcept {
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
        m_keyToGenerations.clear();
        m_depthBooks.clear();
        m_primaryGeneration.store(0);
    }
    m_lastDepthQuoteNs.store(0);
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

void GrowwAdapter::shutdown() noexcept {
    if (m_shutdown.exchange(true)) return;
    m_acceptingCallbacks.store(false);
    setDataCallbacks({});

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
        m_keyToGenerations.clear();
        m_depthBooks.clear();
        m_primaryGeneration.store(0);
    }

    m_liveCv.notify_all();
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
    if (m_liveThread.joinable()) m_liveThread.join();

    std::lock_guard credLock(m_credMutex);
    common::wipeSecret(m_config.credentials.apiSecret);
    common::wipeSecret(m_config.credentials.accessToken);
    common::wipeSecret(m_config.credentials.totpSecret);
}

// ---------------------------------------------------------------------------
// Credentials & authentication
// ---------------------------------------------------------------------------

void GrowwAdapter::setCredentials(GrowwCredentials credentials) {
    std::lock_guard lock(m_credMutex);
    common::wipeSecret(m_config.credentials.apiSecret);
    common::wipeSecret(m_config.credentials.accessToken);
    common::wipeSecret(m_config.credentials.totpSecret);
    m_config.credentials = std::move(credentials);
    groww::GrowwRest::Credentials restCredentials;
    restCredentials.apiKey = m_config.credentials.apiKey;
    restCredentials.apiSecret = m_config.credentials.apiSecret;
    restCredentials.accessToken = m_config.credentials.accessToken;
    restCredentials.totpSecret = m_config.credentials.totpSecret;
    restCredentials.userId = m_config.credentials.userId;
    m_rest.setCredentials(std::move(restCredentials));
}

GrowwCredentials GrowwAdapter::credentials() const {
    std::lock_guard lock(m_credMutex);
    return m_config.credentials;
}

std::string GrowwAdapter::lastCredentialError() const {
    std::lock_guard lock(m_credMutex);
    return m_lastCredentialError;
}

std::string GrowwAdapter::loginUrl() const {
    return m_rest.loginUrl();
}

bool GrowwAdapter::loadCredentials(const std::string& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        std::lock_guard lock(m_credMutex);
        m_lastCredentialError = "Could not open Groww credentials file: " + path;
        return false;
    }
    std::string content((std::istreambuf_iterator<char>(input)),
                        std::istreambuf_iterator<char>());
    return loadCredentialsFromJson(content);
}

bool GrowwAdapter::loadCredentialsFromJson(std::string_view json) {
    try {
        const auto document = nlohmann::json::parse(json.begin(), json.end());
        if (!document.is_object()) {
            std::lock_guard lock(m_credMutex);
            m_lastCredentialError = "Groww credentials must be a JSON object.";
            return false;
        }

        GrowwCredentials credentials;
        credentials.apiKey = firstNonEmpty(document, {"api_key", "apiKey"});
        credentials.apiSecret = firstNonEmpty(document, {"api_secret", "apiSecret"});
        credentials.accessToken =
            firstNonEmpty(document, {"access_token", "accessToken"});
        credentials.totpSecret =
            firstNonEmpty(document, {"totp_secret", "totpSecret"});
        credentials.userId = firstNonEmpty(document, {"user_id", "userId"});

        if (credentials.accessToken.empty() && credentials.apiKey.empty()) {
            std::lock_guard lock(m_credMutex);
            m_lastCredentialError =
                "Provide a Groww access_token, or an api_key to mint one.";
            return false;
        }
        if (credentials.accessToken.empty() && credentials.apiSecret.empty() &&
            credentials.totpSecret.empty()) {
            std::lock_guard lock(m_credMutex);
            m_lastCredentialError =
                "Groww api_secret or totp_secret is required to mint an access "
                "token.";
            return false;
        }

        if (const std::string value = firstNonEmpty(document, {"api_base_url", "apiBaseUrl"});
            !value.empty())
            m_config.apiBaseUrl = value;
        if (const std::string value =
                firstNonEmpty(document, {"instruments_url", "instrumentsUrl"});
            !value.empty())
            m_config.instrumentsUrl = value;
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
        if (const auto value =
                common::optionalInteger(document, "live_poll_interval_ms");
            value && *value > 0)
            m_config.livePollIntervalMs = static_cast<int>(*value);
        if (const auto value =
                common::optionalInteger(document, "depth_refresh_interval_ms");
            value && *value >= 0)
            m_config.depthRefreshIntervalMs = static_cast<int>(*value);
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

        groww::GrowwRest::Endpoints endpoints;
        endpoints.apiBaseUrl = m_config.apiBaseUrl;
        endpoints.instrumentsUrl = m_config.instrumentsUrl;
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
            std::string("Invalid Groww credentials JSON: ") + exception.what();
        return false;
    }
}

bool GrowwAdapter::connect() {
    if (m_shutdown.load()) return false;

    GrowwCredentials credentials = this->credentials();
    if (credentials.accessToken.empty()) {
        std::string error;
        if (!m_rest.generateAccessToken([this] { return m_shutdown.load(); }, &error)) {
            std::lock_guard lock(m_credMutex);
            m_lastCredentialError =
                error.empty() ? "Groww token generation failed." : error;
            return false;
        }
        const auto updated = m_rest.credentials();
        {
            std::lock_guard lock(m_credMutex);
            m_config.credentials.accessToken = updated.accessToken;
            m_lastCredentialError.clear();
        }
        vc::log::info("Groww access token generated for api key %s",
                      maskKey(credentials.apiKey).c_str());
        return true;
    }

    if (m_config.validateTokenOnConnect) {
        std::string error;
        if (!m_rest.validateProfile([this] { return m_shutdown.load(); }, &error)) {
            std::lock_guard lock(m_credMutex);
            m_lastCredentialError =
                error.empty() ? "Groww access token validation failed." : error;
            return false;
        }
    }

    {
        std::lock_guard lock(m_credMutex);
        m_lastCredentialError.clear();
    }
    vc::log::info("Groww session ready (access token configured)");
    return true;
}

bool GrowwAdapter::generateAccessToken() {
    std::string error;
    if (m_rest.generateAccessToken([this] { return m_shutdown.load(); }, &error)) {
        const auto updated = m_rest.credentials();
        std::lock_guard lock(m_credMutex);
        m_config.credentials.accessToken = updated.accessToken;
        m_lastCredentialError.clear();
        return true;
    }
    std::lock_guard lock(m_credMutex);
    m_lastCredentialError =
        error.empty() ? "Groww token generation failed." : error;
    return false;
}

bool GrowwAdapter::connectWithCredentials(std::string_view json, std::string& error) {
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
// Subscriptions & live polling
// ---------------------------------------------------------------------------

std::size_t GrowwAdapter::availableLiveSubscriptionSlots() const noexcept {
    std::lock_guard lock(m_mutex);
    const std::size_t maxSlots = maxLiveSubscriptions();
    const std::size_t used = m_keyToGenerations.size();
    return used >= maxSlots ? 0 : (maxSlots - used);
}

bool GrowwAdapter::hasActiveSubscriptions() const {
    std::lock_guard lock(m_mutex);
    return !m_subscriptions.empty();
}

void GrowwAdapter::promotePrimaryLocked() {
    std::uint64_t latest = 0;
    for (const auto& [generation, sub] : m_subscriptions) {
        if (sub && sub->active.load() && generation > latest) latest = generation;
    }
    m_primaryGeneration.store(latest);
}

void GrowwAdapter::subscribeLive(const std::string& symbol, std::uint64_t generation,
                                 LiveCallback callback) {
    vc::Instrument instrument;
    instrument.symbol = symbol;
    instrument.exchange = m_config.defaultExchange;
    subscribeInternal(instrument, generation, std::move(callback));
}

void GrowwAdapter::subscribeLive(const vc::Instrument& instrument,
                                 std::uint64_t generation, LiveCallback callback) {
    subscribeInternal(instrument, generation, std::move(callback));
}

void GrowwAdapter::subscribeInternal(const vc::Instrument& instrument,
                                     std::uint64_t generation,
                                     LiveCallback callback) {
    if (m_shutdown.load() || !callback) return;

    vc::Instrument target = instrument;
    if (target.exchange.empty()) target.exchange = m_config.defaultExchange;
    if (target.symbol.empty() && target.id.empty()) return;

    if (const auto resolved = resolveInstrument(target);
        resolved && !resolved->growwSymbol.empty()) {
        subscribeResolved(target, *resolved, generation, std::move(callback));
        return;
    }

    // Symbol-only instruments need the instrument master to find their groww
    // symbol. Do that on the REST worker so subscription setup never blocks.
    runRestTask([this, target, generation, callback = std::move(callback)]() mutable {
        if (m_shutdown.load()) return;
        downloadInstrumentCatalog();
        const auto resolved = resolveInstrument(target);
        if (!resolved || resolved->growwSymbol.empty()) {
            vc::log::warn("Groww: could not resolve %s on %s",
                          target.symbol.c_str(), target.exchange.c_str());
            return;
        }
        subscribeResolved(target, *resolved, generation, std::move(callback));
    });
}

void GrowwAdapter::subscribeResolved(const vc::Instrument& instrument,
                                     const ResolvedInstrument& resolved,
                                     std::uint64_t generation, LiveCallback callback) {
    if (m_shutdown.load() || !callback || resolved.growwSymbol.empty()) return;

    removeLiveSubscription(generation);

    auto sub = std::make_shared<Subscription>();
    sub->generation = generation;
    sub->instrument = instrument;
    sub->resolved = resolved;
    sub->key = groww::quoteKey(resolved.exchange, resolved.tradingSymbol);
    if (sub->instrument.exchange.empty())
        sub->instrument.exchange = resolved.exchange;
    if (sub->instrument.symbol.empty())
        sub->instrument.symbol = resolved.tradingSymbol;
    if (sub->instrument.id.empty())
        sub->instrument.id = resolved.growwSymbol;
    sub->callback = std::move(callback);
    sub->option = optionMetaFor(resolved);

    const std::string key = resolved.growwSymbol;
    bool needDepthBook = false;
    bool rejected = false;
    {
        std::lock_guard lock(m_mutex);
        const auto existing = m_keyToGenerations.find(key);
        if (existing == m_keyToGenerations.end() &&
            m_keyToGenerations.size() >= maxLiveSubscriptions()) {
            rejected = true;
        } else {
            m_cancelledGenerations.erase(generation);
            m_subscriptions[generation] = sub;
            auto& generations = m_keyToGenerations[key];
            needDepthBook = generations.empty();
            generations.insert(generation);
            if (needDepthBook) {
                auto& book = m_depthBooks[sub->key];
                if (!book) {
                    book = std::make_shared<common::DepthBook>();
                    book->reserve(groww::kMaxDepthLevels, groww::kMaxDepthLevels);
                }
            }
            promotePrimaryLocked();
        }
    }
    if (rejected) {
        vc::log::warn("Groww: live subscription limit reached (%zu); %s not added",
                      maxLiveSubscriptions(), sub->resolved.growwSymbol.c_str());
        return;
    }

    m_liveCv.notify_all();
}

void GrowwAdapter::unsubscribe(std::uint64_t generation) noexcept {
    removeLiveSubscription(generation);
}

void GrowwAdapter::removeLiveSubscription(std::uint64_t generation) noexcept {
    {
        std::lock_guard lock(m_mutex);
        m_cancelledGenerations.insert(generation);
        const auto it = m_subscriptions.find(generation);
        if (it == m_subscriptions.end()) return;
        const std::string key = it->second ? it->second->resolved.growwSymbol
                                           : std::string{};
        const std::string quoteKeyText = it->second ? it->second->key : std::string{};
        if (it->second) {
            it->second->active.store(false);
            it->second->callback = {};
        }
        m_subscriptions.erase(it);

        if (!key.empty()) {
            auto keyIt = m_keyToGenerations.find(key);
            if (keyIt != m_keyToGenerations.end()) {
                keyIt->second.erase(generation);
                if (keyIt->second.empty()) {
                    m_keyToGenerations.erase(keyIt);
                    m_depthBooks.erase(quoteKeyText);
                }
            }
        }
        promotePrimaryLocked();
    }
    m_liveCv.notify_all();
}

void GrowwAdapter::liveWorker() {
    const auto interval = std::chrono::milliseconds(
        std::max(50, m_config.livePollIntervalMs));
    std::unique_lock lock(m_liveMutex);
    for (;;) {
        m_liveCv.wait_for(lock, interval, [this] { return m_shutdown.load(); });
        if (m_shutdown.load()) return;
        lock.unlock();
        pollLiveOnce();
        lock.lock();
    }
}

void GrowwAdapter::pollLiveOnce() {
    std::vector<std::shared_ptr<Subscription>> subscriptions;
    std::uint64_t primary = 0;
    {
        std::lock_guard lock(m_mutex);
        subscriptions.reserve(m_subscriptions.size());
        for (const auto& [generation, sub] : m_subscriptions) {
            if (sub && sub->active.load()) subscriptions.push_back(sub);
        }
        primary = m_primaryGeneration.load();
    }
    if (subscriptions.empty()) return;

    struct Entry {
        std::string key; // EXCHANGE_SYMBOL
        std::string exchange;
        std::string tradingSymbol;
        std::vector<std::shared_ptr<Subscription>> owners;
    };
    std::unordered_map<std::string, std::vector<Entry>> bySegment;

    for (const auto& sub : subscriptions) {
        if (!sub || sub->resolved.growwSymbol.empty() ||
            sub->resolved.tradingSymbol.empty())
            continue;
        const std::string segment = sub->resolved.segment.empty()
            ? "CASH" : sub->resolved.segment;
        auto& entries = bySegment[segment];
        const std::string key =
            groww::ltpKey(sub->resolved.exchange, sub->resolved.tradingSymbol);
        auto it = std::find_if(entries.begin(), entries.end(),
                               [&](const Entry& entry) { return entry.key == key; });
        if (it == entries.end()) {
            Entry entry;
            entry.key = key;
            entry.exchange = sub->resolved.exchange;
            entry.tradingSymbol = sub->resolved.tradingSymbol;
            entry.owners.push_back(sub);
            entries.push_back(std::move(entry));
        } else {
            it->owners.push_back(sub);
        }
    }

    const std::int64_t cycleTimestamp = nowNs();
    for (auto& [segment, entries] : bySegment) {
        for (std::size_t offset = 0; offset < entries.size();
             offset += groww::kMaxInstrumentsPerLtpRequest) {
            if (m_shutdown.load()) return;

            const std::size_t end = std::min(
                entries.size(), offset + groww::kMaxInstrumentsPerLtpRequest);
            std::vector<std::string> keys;
            keys.reserve(end - offset);
            for (std::size_t i = offset; i < end; ++i) keys.push_back(entries[i].key);

            // Hydrate the session close once per batch so day change is
            // available for watchlist symbols too, not only the primary one.
            bool needsPreviousClose = false;
            for (std::size_t i = offset; i < end && !needsPreviousClose; ++i) {
                for (const auto& sub : entries[i].owners) {
                    if (sub && sub->active.load() && sub->previousClose <= 0.0 &&
                        !sub->previousCloseAttempted) {
                        needsPreviousClose = true;
                        break;
                    }
                }
            }
            if (needsPreviousClose) {
                if (!m_restQuoteLimiter.acquire([this] {
                        return m_shutdown.load() || m_restStop.load();
                    }))
                    return;
                std::unordered_map<std::string, double> closes;
                std::string ohlcError;
                const bool ohlcOk = m_rest.ohlc(
                    segment, keys, closes,
                    [this] { return m_shutdown.load() || m_restStop.load(); },
                    &ohlcError);
                if (!ohlcOk) {
                    vc::log::warn("Groww OHLC batch failed (%s): %s",
                                  segment.c_str(), ohlcError.c_str());
                }
                for (std::size_t i = offset; i < end; ++i) {
                    const Entry& entry = entries[i];
                    const auto closeIt = closes.find(entry.key);
                    const bool haveClose = closeIt != closes.end() &&
                                           std::isfinite(closeIt->second) &&
                                           closeIt->second > 0.0;
                    for (const auto& sub : entry.owners) {
                        if (!sub) continue;
                        if (haveClose && sub->previousClose <= 0.0)
                            sub->previousClose = closeIt->second;
                        sub->previousCloseAttempted = true;
                    }
                }
            }

            if (!m_restQuoteLimiter.acquire([this] {
                    return m_shutdown.load() || m_restStop.load();
                }))
                return;

            std::unordered_map<std::string, double> prices;
            std::string error;
            if (!m_rest.ltp(segment, keys, prices,
                            [this] { return m_shutdown.load() || m_restStop.load(); },
                            &error)) {
                vc::log::warn("Groww LTP batch failed (%s): %s", segment.c_str(),
                              error.c_str());
                continue;
            }

            for (std::size_t i = offset; i < end; ++i) {
                const Entry& entry = entries[i];
                const auto priceIt = prices.find(entry.key);
                if (priceIt == prices.end()) continue;
                const double price = priceIt->second;
                if (!std::isfinite(price) || price <= 0.0) continue;

                for (const auto& sub : entry.owners) {
                    if (!sub || !sub->active.load()) continue;
                    if (sub->hasLastQuote && sub->lastPrice == price) continue;
                    sub->hasLastQuote = true;
                    sub->lastPrice = price;
                    sub->lastTimestampNs = cycleTimestamp;

                    vc::Tick tick;
                    tick.timestamp = cycleTimestamp;
                    tick.price = price;
                    tick.previousClose = sub->previousClose;
                    tick.bid = sub->lastBid;
                    tick.ask = sub->lastAsk;
                    emitTick(sub, tick);
                }
            }
        }
    }

    if (primary != 0) pollDepth(primary);
}

void GrowwAdapter::pollDepth(std::uint64_t primaryGeneration) {
    std::shared_ptr<Subscription> sub;
    std::shared_ptr<common::DepthBook> book;
    {
        std::lock_guard lock(m_mutex);
        const auto it = m_subscriptions.find(primaryGeneration);
        if (it == m_subscriptions.end() || !it->second || !it->second->active.load())
            return;
        sub = it->second;
        const auto bookIt = m_depthBooks.find(sub->key);
        if (bookIt != m_depthBooks.end()) book = bookIt->second;
    }
    if (!sub || sub->resolved.tradingSymbol.empty()) return;

    const std::int64_t now = nowNs();
    const std::int64_t refreshNs =
        std::max(0, m_config.depthRefreshIntervalMs) * 1'000'000ll;
    const std::int64_t last = m_lastDepthQuoteNs.load();
    if (last != 0 && now - last < refreshNs) return;
    m_lastDepthQuoteNs.store(now);

    if (!m_restQuoteLimiter.acquire([this] {
            return m_shutdown.load() || m_restStop.load();
        }))
        return;

    groww::GrowwRest::RestQuote quote;
    std::string error;
    if (!m_rest.quote(sub->resolved.exchange, sub->resolved.segment,
                      sub->resolved.tradingSymbol, quote,
                      [this] { return m_shutdown.load() || m_restStop.load(); },
                      &error)) {
        vc::log::warn("Groww quote failed for %s: %s",
                      sub->resolved.growwSymbol.c_str(), error.c_str());
        return;
    }

    if (!sub->active.load() || m_shutdown.load()) return;

    if (quote.previousClose > 0.0) sub->previousClose = quote.previousClose;
    if (quote.bid > 0.0) sub->lastBid = quote.bid;
    if (quote.ask > 0.0) sub->lastAsk = quote.ask;

    if (book) {
        std::vector<common::DepthBook::Level> bids;
        std::vector<common::DepthBook::Level> asks;
        bids.reserve(quote.bids.size());
        asks.reserve(quote.asks.size());
        for (const auto& level : quote.bids)
            bids.push_back({level.price, level.quantity, -1});
        for (const auto& level : quote.asks)
            asks.push_back({level.price, level.quantity, -1});
        book->replaceSide(common::DepthBook::Side::Bid,
                          std::span<const common::DepthBook::Level>(bids));
        book->replaceSide(common::DepthBook::Side::Ask,
                          std::span<const common::DepthBook::Level>(asks));
        if (sub->generation == m_primaryGeneration.load())
            publishDepth(book->levels());
    }

    if (quote.ltp > 0.0 &&
        (!sub->hasLastQuote || sub->lastPrice != quote.ltp)) {
        sub->hasLastQuote = true;
        sub->lastPrice = quote.ltp;
        sub->lastTimestampNs =
            quote.timestampNs > 0 ? quote.timestampNs : nowNs();

        vc::Tick tick;
        tick.timestamp = sub->lastTimestampNs;
        tick.price = quote.ltp;
        tick.previousClose = sub->previousClose;
        tick.bid = sub->lastBid;
        tick.ask = sub->lastAsk;
        emitTick(sub, tick);
    }

    emitQuoteData(sub, quote);
}

void GrowwAdapter::emitQuoteData(const std::shared_ptr<Subscription>& subscription,
                                 const groww::GrowwRest::RestQuote& quote) {
    if (!subscription || !subscription->active.load() ||
        !m_acceptingCallbacks.load() || m_shutdown.load())
        return;

    const std::int64_t timestamp =
        quote.timestampNs > 0 ? quote.timestampNs : nowNs();

    if (subscription->option) {
        const auto& meta = *subscription->option;
        vc::OptionQuoteUpdate update;
        update.contract.underlying = meta.underlyingKey;
        update.contract.expiry = meta.expiryNs;
        update.contract.strikePrice = meta.strike;
        update.contract.right = meta.right;
        update.timestamp = timestamp;
        if (quote.ltp > 0.0) update.ltp = quote.ltp;
        if (quote.openInterest > 0.0) update.openInterest = quote.openInterest;
        if (quote.bid > 0.0) update.bid = quote.bid;
        if (quote.ask > 0.0) update.ask = quote.ask;
        publishOptionQuote(update);

        if (quote.lastTradeTimeNs > 0 &&
            quote.lastTradeTimeNs > subscription->lastTradeTimeNs &&
            quote.lastQuantity > 0.0 &&
            timestamp - quote.lastTradeTimeNs < 10ll * kNsPerSecond) {
            const double multiplier = meta.multiplier > 0.0 ? meta.multiplier : 1.0;
            vc::OptionFlowTrade trade;
            trade.timestamp = quote.lastTradeTimeNs;
            trade.right = meta.right;
            trade.price = quote.ltp;
            trade.quantity = quote.lastQuantity / multiplier;
            trade.multiplier = multiplier;
            if (quote.bid > 0.0) trade.bid = quote.bid;
            if (quote.ask > 0.0) trade.ask = quote.ask;
            trade.underlying = meta.underlyingCode;
            trade.underlyingKey = meta.underlyingKey;
            trade.contractId = subscription->instrument.cacheKey();
            publishOptionTrade(trade);
        }
        if (quote.lastTradeTimeNs > subscription->lastTradeTimeNs)
            subscription->lastTradeTimeNs = quote.lastTradeTimeNs;
    }
}

void GrowwAdapter::emitTick(const std::shared_ptr<Subscription>& subscription,
                            const vc::Tick& tick) {
    if (!subscription || !subscription->active.load() ||
        !m_acceptingCallbacks.load())
        return;
    if (cancelled(subscription->generation)) return;
    if (subscription->callback)
        subscription->callback(subscription->generation, tick);
}

void GrowwAdapter::publishDepth(std::span<const vc::MarketDepthLevel> levels) {
    if (!m_acceptingCallbacks.load() || m_shutdown.load()) return;
    publishMarketDepth(levels);
}

// ---------------------------------------------------------------------------
// History
// ---------------------------------------------------------------------------

void GrowwAdapter::requestHistory(const vc::MarketHistoryRequest& request,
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

bool GrowwAdapter::cancelled(std::uint64_t generation) const {
    std::lock_guard lock(m_mutex);
    if (m_cancelledGenerations.contains(generation)) return true;
    const auto it = m_subscriptions.find(generation);
    if (it != m_subscriptions.end() && it->second && !it->second->active.load())
        return true;
    return false;
}

void GrowwAdapter::finishHistory(std::uint64_t generation) noexcept {
    std::lock_guard lock(m_mutex);
    const auto it = m_pendingHistory.find(generation);
    if (it == m_pendingHistory.end()) return;
    if (it->second <= 1) m_pendingHistory.erase(it);
    else --it->second;
}

void GrowwAdapter::historyWorker() {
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

bool GrowwAdapter::throttleHistory(std::uint64_t generation) {
    return m_historyLimiter.acquire([this, generation] {
        return m_shutdown.load() || cancelled(generation);
    });
}

void GrowwAdapter::runHistory(HistoryJob job) {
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
    const auto resolution = groww::chooseResolution(tfSeconds);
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
    if (!resolved || resolved->growwSymbol.empty()) {
        vc::log::warn("Groww history: could not resolve %s on %s",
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

bool GrowwAdapter::fetchCandlesChunked(const ResolvedInstrument& resolved,
                                       const groww::Resolution& resolution,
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

        const std::string startTime = groww::formatDateTimeIst(range.beginNs);
        const std::string endTime = groww::formatDateTimeIst(range.endNs);

        bool ok = false;
        std::string error;
        for (int attempt = 0; attempt < 2; ++attempt) {
            if (!throttleHistory(generation)) return false;
            std::vector<vc::Candle> chunk;
            ok = m_rest.history(
                resolved.exchange, resolved.segment, resolved.growwSymbol,
                resolution.intervalName, startTime, endTime, chunk,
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
            m_historyLimiter.deferFor(std::chrono::milliseconds(1'500));
            if (attempt == 0) {
                vc::log::warn("Groww history chunk retry (%s %s): %s",
                              resolved.growwSymbol.c_str(), startTime.c_str(),
                              error.c_str());
            }
        }
        if (!ok) {
            vc::log::warn("Groww history chunk failed (%s %s): %s",
                          resolved.growwSymbol.c_str(), startTime.c_str(),
                          error.c_str());
            return false;
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// REST worker & fallback quotes
// ---------------------------------------------------------------------------

void GrowwAdapter::restWorker() {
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

void GrowwAdapter::runRestTask(std::function<void()> task) {
    if (m_shutdown.load() || !task) return;
    {
        std::lock_guard lock(m_restMutex);
        if (m_restStop) return;
        m_restQueue.push_back(std::move(task));
    }
    m_restCv.notify_one();
}

void GrowwAdapter::requestRestLiveQuotes(std::vector<vc::Instrument> instruments,
                                         RestLiveQuotesCallback callback) {
    if (!callback) return;
    if (m_shutdown.load() || instruments.empty()) {
        callback({});
        return;
    }

    runRestTask([this, instruments = std::move(instruments),
                 callback = std::move(callback)]() mutable {
        if (catalogEmpty()) downloadInstrumentCatalog();

        struct Entry {
            std::string key;
            std::string exchange;
            std::string tradingSymbol;
            vc::Instrument instrument;
        };
        std::unordered_map<std::string, std::vector<Entry>> bySegment;
        for (const auto& instrument : instruments) {
            const auto resolved = resolveInstrument(instrument);
            if (!resolved || resolved->tradingSymbol.empty()) continue;
            Entry entry;
            entry.key = groww::ltpKey(resolved->exchange, resolved->tradingSymbol);
            entry.exchange = resolved->exchange;
            entry.tradingSymbol = resolved->tradingSymbol;
            entry.instrument = instrument;
            auto& entries = bySegment[resolved->segment];
            const auto existing = std::find_if(
                entries.begin(), entries.end(),
                [&](const Entry& candidate) { return candidate.key == entry.key; });
            if (existing == entries.end()) entries.push_back(std::move(entry));
        }

        std::vector<RestLiveQuote> results;
        for (auto& [segment, entries] : bySegment) {
            for (std::size_t offset = 0; offset < entries.size();
                 offset += groww::kMaxInstrumentsPerLtpRequest) {
                if (m_shutdown.load()) break;
                if (!m_restQuoteLimiter.acquire(
                        [this] { return m_restStop || m_shutdown.load(); }))
                    break;

                const std::size_t end = std::min(
                    entries.size(), offset + groww::kMaxInstrumentsPerLtpRequest);
                std::vector<std::string> keys;
                keys.reserve(end - offset);
                for (std::size_t i = offset; i < end; ++i)
                    keys.push_back(entries[i].key);

                std::unordered_map<std::string, double> prices;
                std::string error;
                if (!m_rest.ltp(
                        segment, keys, prices,
                        [this] { return m_restStop || m_shutdown.load(); }, &error)) {
                    vc::log::warn("Groww REST quotes failed: %s", error.c_str());
                    continue;
                }

                const std::int64_t fallbackTs = nowNs();
                for (std::size_t i = offset; i < end; ++i) {
                    const auto priceIt = prices.find(entries[i].key);
                    if (priceIt == prices.end()) continue;
                    RestLiveQuote item;
                    item.instrument = entries[i].instrument;
                    item.tick.timestamp = fallbackTs;
                    item.tick.price = priceIt->second;
                    results.push_back(std::move(item));
                }
            }
        }

        if (m_acceptingCallbacks.load() && !m_shutdown.load())
            callback(std::move(results));
    });
}

// ---------------------------------------------------------------------------
// Instrument catalog & options
// ---------------------------------------------------------------------------

std::size_t GrowwAdapter::refreshInstrumentCatalog() {
    {
        std::lock_guard lock(m_catalogLoadMutex);
        m_catalogAttempted = false;
    }
    return downloadInstrumentCatalog();
}

std::vector<vc::Instrument> GrowwAdapter::instruments() const {
    std::lock_guard lock(m_mutex);
    std::vector<vc::Instrument> out;
    out.reserve(m_catalog.size());
    for (const auto& record : m_catalog) out.push_back(record.instrument);
    return out;
}

std::vector<vc::Instrument> GrowwAdapter::chartInstruments() {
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

std::optional<vc::Instrument> GrowwAdapter::lookupInstrument(
    const std::string& exchange, const std::string& symbol) {
    if (catalogEmpty()) downloadInstrumentCatalog();
    const std::string canonical = groww::canonicalExchange(exchange);
    const std::string target = trimCopy(symbol);
    if (target.empty()) return std::nullopt;

    std::lock_guard lock(m_mutex);
    const auto find = [&](std::string_view candidate) -> std::optional<vc::Instrument> {
        const auto bySymbol =
            m_resolvedBySymbol.find(groww::quoteKey(canonical, candidate));
        if (bySymbol != m_resolvedBySymbol.end()) {
            const auto instrumentIt =
                m_instrumentByGrowwSymbol.find(bySymbol->second.growwSymbol);
            if (instrumentIt != m_instrumentByGrowwSymbol.end())
                return instrumentIt->second;
        }
        const auto byGrowwSymbol = m_resolvedByGrowwSymbol.find(std::string(candidate));
        if (byGrowwSymbol != m_resolvedByGrowwSymbol.end()) {
            const auto instrumentIt =
                m_instrumentByGrowwSymbol.find(byGrowwSymbol->second.growwSymbol);
            if (instrumentIt != m_instrumentByGrowwSymbol.end())
                return instrumentIt->second;
        }
        return std::nullopt;
    };
    if (auto found = find(target)) return found;
    const std::string upper = upperAscii(target);
    if (upper != target) {
        if (auto found = find(upper)) return found;
    }
    const auto underlyingIt =
        m_underlyingByCode.find(groww::underlyingCode(target));
    if (underlyingIt != m_underlyingByCode.end()) return underlyingIt->second;
    return std::nullopt;
}

std::size_t GrowwAdapter::downloadInstrumentCatalog() {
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

    std::string csv;
    if (auto cached = BrokerInstrumentMasterCache::loadFresh(kCatalogCacheKey)) {
        csv = std::move(*cached);
    } else {
        const auto response = m_rest.downloadInstruments(
            [this] { return m_shutdown.load(); }, m_config.masterTimeoutSeconds);
        if (response.ok() && !response.body.empty()) {
            (void)BrokerInstrumentMasterCache::store(kCatalogCacheKey, response.body);
            csv = response.body;
        } else if (auto stale =
                       BrokerInstrumentMasterCache::loadMostRecent(kCatalogCacheKey)) {
            csv = std::move(*stale);
        } else {
            vc::log::warn("Groww instrument master download failed: HTTP %ld %s",
                          response.status, response.error.c_str());
        }
    }

    std::vector<groww::InstrumentRecord> parsed;
    if (!csv.empty()) (void)groww::parseInstrumentCsv(csv, parsed);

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
    vc::log::info("Groww instrument catalog loaded: %zu records", count);
    return count;
}

void GrowwAdapter::rebuildCatalogIndexes() {
    m_optionMetaByGrowwSymbol.clear();
    m_underlyingByCode.clear();
    m_resolvedByGrowwSymbol.clear();
    m_resolvedBySymbol.clear();
    m_resolvedBySymbolOnly.clear();
    m_instrumentByGrowwSymbol.clear();
    m_instrumentTypeByGrowwSymbol.clear();

    std::unordered_set<std::string> optionUnderlyings;
    for (const auto& record : m_catalog) {
        if (record.isOption && !record.underlyingCode.empty())
            optionUnderlyings.insert(record.underlyingCode);
    }

    for (auto& record : m_catalog) {
        if (!record.isOption && !record.underlyingCode.empty() &&
            optionUnderlyings.contains(record.underlyingCode))
            record.instrument.supportsOptions = true;
    }

    for (const auto& record : m_catalog) {
        const std::string& key = record.instrument.id;
        m_instrumentTypeByGrowwSymbol[key] = record.instrumentType;

        ResolvedInstrument resolved;
        resolved.growwSymbol = key;
        resolved.exchange = record.exchange;
        resolved.segment = record.segment;
        resolved.tradingSymbol = record.tradingSymbol;
        resolved.exchangeToken = record.exchangeToken;
        resolved.instrumentType = record.instrumentType;
        resolved.isIndex = record.isIndex;

        m_resolvedByGrowwSymbol[key] = resolved;
        m_resolvedBySymbol[groww::quoteKey(record.exchange, record.tradingSymbol)] =
            resolved;
        m_resolvedBySymbolOnly.try_emplace(record.tradingSymbol, resolved);
        m_instrumentByGrowwSymbol[key] = record.instrument;

        if (!record.isOption && !record.isFuture) {
            const std::string& code = record.underlyingCode;
            if (!code.empty()) {
                auto it = m_underlyingByCode.find(code);
                if (it == m_underlyingByCode.end() ||
                    (it->second.exchange != "NSE" && record.exchange == "NSE")) {
                    m_underlyingByCode[code] = record.instrument;
                }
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
        m_optionMetaByGrowwSymbol[record.instrument.id] = std::move(meta);
    }
}

std::shared_ptr<const GrowwAdapter::OptionMeta> GrowwAdapter::optionMetaFor(
    const ResolvedInstrument& resolved) const {
    std::lock_guard lock(m_mutex);
    const auto it = m_optionMetaByGrowwSymbol.find(resolved.growwSymbol);
    return it != m_optionMetaByGrowwSymbol.end() ? it->second : nullptr;
}

std::string GrowwAdapter::underlyingCodeFor(const vc::Instrument& instrument) const {
    std::lock_guard lock(m_mutex);
    const std::string id = trimCopy(instrument.id);
    if (!id.empty()) {
        if (const auto optionIt = m_optionMetaByGrowwSymbol.find(id);
            optionIt != m_optionMetaByGrowwSymbol.end())
            return optionIt->second->underlyingCode;
    }
    if (!instrument.symbol.empty()) return groww::underlyingCode(instrument.symbol);
    if (!id.empty()) return groww::underlyingCode(id);
    if (!instrument.name.empty()) return groww::underlyingCode(instrument.name);
    return {};
}

vc::Instrument GrowwAdapter::underlyingInstrumentFor(const std::string& code) const {
    std::lock_guard lock(m_mutex);
    const auto it = m_underlyingByCode.find(code);
    return it != m_underlyingByCode.end() ? it->second : vc::Instrument{};
}

std::int64_t GrowwAdapter::nearestExpiryFor(const std::string& code) const {
    std::lock_guard lock(m_mutex);
    const std::int64_t now = nowNs();
    std::int64_t nearest = 0;
    for (const auto& record : m_catalog) {
        if (!record.isOption || record.underlyingCode != code) continue;
        // Expiry is a calendar date stored at UTC midnight; keep the contract
        // selectable for the whole expiry day.
        if (record.expiryNs + kSecondsPerDay * kNsPerSecond < now) continue;
        if (nearest == 0 || record.expiryNs < nearest) nearest = record.expiryNs;
    }
    return nearest;
}

void GrowwAdapter::requestOptionInstruments(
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

void GrowwAdapter::requestOptionGreeks(const vc::Instrument& underlying,
                                       vc::TimestampNs expiry) {
    if (m_shutdown.load()) return;

    vc::Instrument target = underlying;
    if (target.exchange.empty()) target.exchange = m_config.defaultExchange;
    std::string exchange = groww::canonicalExchange(target.exchange);
    if (exchange.empty()) exchange = defaultExchange();
    const std::string underlyingKey = target.cacheKey();
    const std::string code = underlyingCodeFor(target);

    runRestTask([this, target, expiry, exchange, underlyingKey, code] {
        if (catalogEmpty()) downloadInstrumentCatalog();
        if (code.empty()) {
            vc::log::warn("Groww option chain: could not resolve %s",
                          target.symbol.c_str());
            return;
        }

        std::int64_t selectedExpiry = expiry;
        if (selectedExpiry <= 0) selectedExpiry = nearestExpiryFor(code);
        if (selectedExpiry <= 0) return;

        const std::string expiryDate = groww::formatDateUtc(selectedExpiry);
        if (expiryDate.empty()) return;

        if (!m_optionChainLimiter.acquire(
                [this] { return m_restStop || m_shutdown.load(); }))
            return;

        groww::GrowwRest::OptionChainResult chain;
        std::string error;
        if (!m_rest.optionChain(
                exchange, code, expiryDate, chain,
                [this] { return m_restStop || m_shutdown.load(); }, &error)) {
            vc::log::warn("Groww option chain failed (%s %s): %s", code.c_str(),
                          expiryDate.c_str(), error.c_str());
            return;
        }
        if (m_shutdown.load()) return;

        const std::int64_t timestamp = nowNs();
        for (const auto& row : chain.rows) {
            if (row.strike <= 0.0) continue;

            vc::OptionQuoteUpdate quote;
            quote.contract.underlying = underlyingKey;
            quote.contract.expiry = selectedExpiry;
            quote.contract.strikePrice = row.strike;
            quote.contract.right = row.right;
            quote.timestamp = timestamp;
            if (row.ltp > 0.0) quote.ltp = row.ltp;
            if (row.openInterest > 0.0) quote.openInterest = row.openInterest;
            if (row.hasGreeks) {
                quote.delta = row.delta;
                quote.gamma = row.gamma;
                quote.theta = row.theta;
                quote.vega = row.vega;
                quote.rho = row.rho;
                quote.impliedVolatility = row.impliedVolatility;
            }
            if (m_shutdown.load() || !m_acceptingCallbacks.load()) return;
            publishOptionQuote(quote);

            if (row.hasGreeks) {
                vc::OptionGreeks greeks;
                greeks.timestamp = timestamp;
                greeks.delta = row.delta;
                greeks.gamma = row.gamma;
                greeks.theta = row.theta;
                greeks.vega = row.vega;
                greeks.rho = row.rho;
                publishOptionGreeks(greeks);
            }
        }
    });
}

// ---------------------------------------------------------------------------
// Resolution helpers
// ---------------------------------------------------------------------------

std::string GrowwAdapter::defaultExchange() const noexcept {
    const std::string canonical = groww::canonicalExchange(m_config.defaultExchange);
    return canonical.empty() ? "NSE" : canonical;
}

bool GrowwAdapter::catalogEmpty() const {
    std::lock_guard lock(m_mutex);
    return m_catalog.empty();
}

std::optional<GrowwAdapter::ResolvedInstrument> GrowwAdapter::resolveInstrument(
    const vc::Instrument& instrument) const {
    std::string exchange = groww::canonicalExchange(instrument.exchange);
    if (exchange.empty()) exchange = defaultExchange();

    const std::string id = trimCopy(instrument.id);
    const std::string symbol = upperAscii(trimCopy(instrument.symbol));

    std::lock_guard lock(m_mutex);

    if (!id.empty()) {
        const auto byGrowwSymbol = m_resolvedByGrowwSymbol.find(id);
        if (byGrowwSymbol != m_resolvedByGrowwSymbol.end())
            return byGrowwSymbol->second;
    }

    if (!symbol.empty()) {
        const auto bySymbol =
            m_resolvedBySymbol.find(groww::quoteKey(exchange, symbol));
        if (bySymbol != m_resolvedBySymbol.end()) return bySymbol->second;
        const auto bySymbolOnly = m_resolvedBySymbolOnly.find(symbol);
        if (bySymbolOnly != m_resolvedBySymbolOnly.end())
            return bySymbolOnly->second;
    }

    const std::string code = groww::underlyingCode(!symbol.empty() ? symbol : id);
    if (!code.empty()) {
        const auto underlyingIt = m_underlyingByCode.find(code);
        if (underlyingIt != m_underlyingByCode.end() &&
            !underlyingIt->second.id.empty()) {
            const auto resolvedIt =
                m_resolvedByGrowwSymbol.find(underlyingIt->second.id);
            if (resolvedIt != m_resolvedByGrowwSymbol.end())
                return resolvedIt->second;
        }
    }

    // Symbol-only instruments may not be in the master (for example a brand
    // new listing). Return a best-effort identity so live polling still works.
    if (!id.empty() || !symbol.empty()) {
        ResolvedInstrument resolved;
        resolved.growwSymbol = !id.empty() ? id : symbol;
        resolved.exchange = exchange;
        resolved.segment = "CASH";
        resolved.tradingSymbol = !symbol.empty() ? symbol : id;
        return resolved;
    }
    return std::nullopt;
}

// Self-registration: the aggregate registry cannot be edited, so the adapter
// translation unit registers itself. The macro token-pastes its type argument,
// so it must be invoked where the unqualified class name is visible.
VC_REGISTER_BROKER("groww", GrowwAdapter)

} // namespace vc::brokers
