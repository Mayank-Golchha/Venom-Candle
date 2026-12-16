#include "AngelOneAdapter.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <initializer_list>
#include <iostream>
#include <iterator>
#include <limits>
#include <sstream>
#include <utility>
#include <vector>

#include "nlohmann/json.hpp"
#include "brokers/BrokerInstrumentMasterCache.h"
#include "brokers/common/HistoryUtils.h"
#include "brokers/common/Totp.h"
#include "utils/Log.h"

namespace vc::brokers {

namespace {

void tokenKeyInto(std::string& out, int exchangeType, std::string_view token) {
    out.clear();
    out.reserve(24 + token.size());
    out += std::to_string(exchangeType);
    out.push_back(':');
    out.append(token.data(), token.size());
}

std::string tokenKey(int exchangeType, std::string_view token) {
    std::string key;
    tokenKeyInto(key, exchangeType, token);
    return key;
}

// Local symbol index key: upper-case "EXCHANGE:SYMBOL" (allocation-light).
std::string symbolKey(std::string_view exchange, std::string_view symbol) {
    std::string key;
    key.reserve(exchange.size() + 1 + symbol.size());
    for (char c : exchange) key.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
    key.push_back(':');
    for (char c : symbol) key.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
    return key;
}

std::string optionUnderlyingSymbol(std::string_view symbol) {
    std::string normalized;
    normalized.reserve(symbol.size());
    for (char c : symbol) normalized.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
    constexpr std::string_view equitySuffix = "-EQ";
    if (normalized.size() > equitySuffix.size() &&
        normalized.compare(normalized.size() - equitySuffix.size(), equitySuffix.size(), equitySuffix) == 0)
        normalized.resize(normalized.size() - equitySuffix.size());
    return normalized;
}

std::int64_t nowNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

std::string localTimestamp() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t value = std::chrono::system_clock::to_time_t(now);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &value);
#else
    localtime_r(&value, &local);
#endif
    std::ostringstream out;
    out << std::put_time(&local, "%Y-%m-%d %H:%M:%S");
    return out.str();
}

bool allDigits(std::string_view s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c); });
}

std::string exchangeOf(const vc::Instrument& instrument, const std::string& fallback) {
    return angelone::canonicalExchange(instrument.exchange.empty() ? fallback : instrument.exchange);
}

int safeHistoryRangeDays(const angelone::CandleInterval& interval) {
    return std::max(1, interval.maxDaysPerRequest - angelone::kHistoryRangeSafetyDays);
}

// Angel One WebSocket subscribe/unsubscribe payload.
std::string wsPayload(const std::string& correlationId, int action, int mode,
                      const std::vector<std::pair<int, std::vector<std::string>>>& tokenList) {
    nlohmann::json list = nlohmann::json::array();
    for (const auto& [exchangeType, tokens] : tokenList) {
        list.push_back({{"exchangeType", exchangeType}, {"tokens", tokens}});
    }
    nlohmann::json msg = {
        {"correlationID", correlationId},
        {"action", action},
        {"params", {{"mode", mode}, {"tokenList", list}}},
    };
    return msg.dump();
}

std::optional<double> jsonOptDouble(const nlohmann::json& row, const char* key) {
    if (!row.is_object() || !row.contains(key)) return std::nullopt;
    const auto& v = row[key];
    double d = 0.0;
    if (v.is_number()) d = v.get<double>();
    else if (v.is_string()) { try { d = std::stod(v.get<std::string>()); } catch (...) { return std::nullopt; } }
    else return std::nullopt;
    if (!std::isfinite(d)) return std::nullopt;
    return d;
}

std::string jsonText(const nlohmann::json& row, const char* key, std::string fallback = {}) {
    if (!row.is_object() || !row.contains(key)) return fallback;
    const auto& value = row[key];
    if (value.is_string()) return value.get<std::string>();
    if (value.is_number()) return value.dump();
    return fallback;
}

} // namespace

// ---------------------------------------------------------------------------
// Construction / teardown
// ---------------------------------------------------------------------------

AngelOneAdapter::AngelOneAdapter(AngelOneConfig config)
    : m_config(std::move(config)) {
    m_candleLimiter.setInterval(std::chrono::milliseconds(std::max(0, m_config.historyRequestSpacingMs)));
    const int quoteRate = restLiveQuoteRequestsPerMinute();
    m_restQuoteLimiter.setInterval(quoteRate > 0
        ? std::chrono::milliseconds(60'000 / quoteRate)
        : std::chrono::milliseconds(0));
    m_optionGreekLimiter.setInterval(std::chrono::milliseconds(
        std::max(0, m_config.optionGreekRequestSpacingMs)));
    m_depthBook.reserve(20, 20);

    angelone::AngelOneRest::Endpoints ep;
    ep.restBaseUrl = m_config.restBaseUrl;
    ep.scripMasterUrl = m_config.scripMasterUrl;
    m_rest.setEndpoints(std::move(ep));
    m_rest.clientLocalIp = m_config.clientLocalIp;
    m_rest.clientPublicIp = m_config.clientPublicIp;
    m_rest.macAddress = m_config.macAddress;
    m_rest.timeoutSeconds = m_config.restTimeoutSeconds;
    angelone::AngelOneRest::Credentials rc;
    rc.apiKey = m_config.credentials.apiKey;
    rc.clientCode = m_config.credentials.clientCode;
    rc.jwtToken = m_config.credentials.jwtToken;
    rc.refreshToken = m_config.credentials.refreshToken;
    rc.feedToken = m_config.credentials.feedToken;
    m_rest.setCredentials(std::move(rc));

    startWorkers();
}

AngelOneAdapter::~AngelOneAdapter() { shutdown(); }

void AngelOneAdapter::startWorkers() {
    m_historyThread = std::thread([this] { historyWorker(); });
    const std::size_t n = std::max<std::size_t>(1, m_config.restWorkerCount);
    m_restThreads.reserve(n);
    for (std::size_t i = 0; i < n; ++i) m_restThreads.emplace_back([this] { restWorker(); });
}

void AngelOneAdapter::shutdown() noexcept {
    if (m_shutdown.exchange(true)) return;
    m_acceptingCallbacks.store(false);

    try {
        std::lock_guard lock(m_mutex);
        for (auto& [gen, sub] : m_subscriptions) { (void)gen; if (sub) sub->active.store(false); }
        m_subscriptions.clear();
        m_tokenToGenerations.clear();
        m_tokenRegistry.clear();
        m_symbolToToken.clear();
        m_optionUnderlyingKeys.clear();
        m_scripCatalog.clear();
        m_pendingHistory.clear();
        m_cancelledGenerations.clear();
    } catch (...) {}

    try {
        { std::lock_guard lock(m_historyMutex); m_historyStop = true; m_historyQueue.clear(); }
        m_historyCv.notify_all();
        if (m_historyThread.joinable()) m_historyThread.join();
    } catch (...) {}

    try {
        { std::lock_guard lock(m_restMutex); m_restStop = true; m_restQueue.clear(); }
        m_restCv.notify_all();
        for (auto& t : m_restThreads) if (t.joinable()) t.join();
        m_restThreads.clear();
    } catch (...) {}

    stopWebSocket();

    try {
        std::lock_guard lock(m_credMutex);
        wipeSecret(m_password);
        wipeSecret(m_totpSecret);
        m_lastCredentialError.clear();
    } catch (...) {}
    wipeSecret(m_config.credentials.jwtToken);
    wipeSecret(m_config.credentials.refreshToken);
    wipeSecret(m_config.credentials.feedToken);
    try { m_rest.setCredentials({}); } catch (...) {}
}

// ---------------------------------------------------------------------------
// Authentication
// ---------------------------------------------------------------------------

void AngelOneAdapter::setCredentials(AngelOneCredentials credentials) {
    m_config.credentials = credentials;
    angelone::AngelOneRest::Credentials rc;
    rc.apiKey = credentials.apiKey;
    rc.clientCode = credentials.clientCode;
    rc.jwtToken = credentials.jwtToken;
    rc.refreshToken = credentials.refreshToken;
    rc.feedToken = credentials.feedToken;
    m_rest.setCredentials(std::move(rc));
    if (m_wsStarted) { stopWebSocket(); m_wsStarted = false; ensureWebSocket(); }
}

AngelOneCredentials AngelOneAdapter::credentials() const {
    auto c = m_rest.credentials();
    AngelOneCredentials out;
    out.apiKey = c.apiKey; out.clientCode = c.clientCode; out.jwtToken = c.jwtToken;
    out.refreshToken = c.refreshToken; out.feedToken = c.feedToken;
    return out;
}

bool AngelOneAdapter::loginWithPassword(const std::string& clientCode,
                                        const std::string& password,
                                        const std::string& totp) {
    {
        std::lock_guard lock(m_credMutex);
        m_lastCredentialError.clear();
    }
    std::string loginError;
    const bool ok = m_rest.loginWithPassword(clientCode, password, totp,
        [this] { return m_shutdown.load(); }, &loginError);
    if (!ok) {
        std::lock_guard lock(m_credMutex);
        m_lastCredentialError = loginError.empty()?"Angel One login failed.":"Angel One login failed: "+loginError;
        return false;
    }
    {
        auto c = m_rest.credentials();
        m_config.credentials.apiKey = c.apiKey;
        m_config.credentials.clientCode = c.clientCode;
        m_config.credentials.jwtToken = c.jwtToken;
        m_config.credentials.refreshToken = c.refreshToken;
        m_config.credentials.feedToken = c.feedToken;
        if (m_wsStarted) { stopWebSocket(); m_wsStarted = false; ensureWebSocket(); }
    }
    return true;
}

bool AngelOneAdapter::renewToken() {
    const bool ok = m_rest.renewToken([this] { return m_shutdown.load(); });
    if (ok) {
        auto c = m_rest.credentials();
        m_config.credentials.jwtToken = c.jwtToken;
        m_config.credentials.feedToken = c.feedToken;
        if (m_wsStarted) { stopWebSocket(); m_wsStarted = false; ensureWebSocket(); }
    }
    return ok;
}

// ---------------------------------------------------------------------------
// credentials.json
// ---------------------------------------------------------------------------

void AngelOneAdapter::wipeSecret(std::string& value) noexcept {
    common::wipeSecret(value);
}

std::string AngelOneAdapter::lastCredentialError() const {
    std::lock_guard lock(m_credMutex);
    return m_lastCredentialError;
}

bool AngelOneAdapter::loadCredentials(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        std::lock_guard lock(m_credMutex);
        m_lastCredentialError = "cannot open credentials file: " + path;
        return false;
    }
    std::string json((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    return loadCredentialsFromJson(json);
}

bool AngelOneAdapter::loadCredentialsFromJson(std::string_view json) {
    // Field names mirror Angel One's login/token response and header names.
    // Unknown keys are ignored so the file can carry host-specific extras.
    nlohmann::json doc;
    try {
        doc = nlohmann::json::parse(json.begin(), json.end());
    } catch (const std::exception&) {
        std::lock_guard lock(m_credMutex);
        m_lastCredentialError = "credentials file is not valid JSON";
        return false;
    }
    if (!doc.is_object()) {
        std::lock_guard lock(m_credMutex);
        m_lastCredentialError = "credentials root must be a JSON object";
        return false;
    }

    auto lookup = [&doc](const char* key) -> std::string {
        const auto it = doc.find(key);
        if (it == doc.end() || it->is_null()) return {};
        if (it->is_string()) return it->get<std::string>();
        if (it->is_number_integer()) return std::to_string(it->get<long long>());
        return {};
    };
    // Accept our documented snake_case keys and Angel One's native camelCase
    // names (jwtToken/refreshToken/feedToken/clientcode) so a login response
    // can be pasted directly.
    auto text = [&lookup](std::initializer_list<const char*> keys) -> std::string {
        for (const char* key : keys) {
            if (std::string value = lookup(key); !value.empty()) return value;
        }
        return {};
    };

    AngelOneCredentials creds;
    creds.apiKey = text({"api_key", "apiKey"});
    creds.clientCode = text({"client_code", "clientCode", "clientcode", "client_id", "userId"});
    creds.jwtToken = text({"jwt_token", "jwtToken"});
    creds.refreshToken = text({"refresh_token", "refreshToken"});
    creds.feedToken = text({"feed_token", "feedToken"});

    if (creds.apiKey.empty() || creds.clientCode.empty()) {
        std::lock_guard lock(m_credMutex);
        m_lastCredentialError =
            "credentials require non-empty 'api_key' and 'client_code' (aliases: apiKey, clientcode)";
        return false;
    }

    // Optional endpoint/identity overrides; secrets are never logged.
    const std::string restBase = text({"rest_base_url", "restBaseUrl"});
    const std::string wsUrl = text({"websocket_url", "webSocketUrl"});
    const std::string scripUrl = text({"scrip_master_url", "scripMasterUrl"});
    const std::string localIp = text({"client_local_ip", "clientLocalIp"});
    const std::string publicIp = text({"client_public_ip", "clientPublicIp"});
    const std::string mac = text({"mac_address", "macAddress"});
    const std::string defaultExchange = text({"default_exchange", "defaultExchange"});

    {
        std::lock_guard lock(m_credMutex);
        m_password = lookup("password");
        m_totpSecret = lookup("totp_secret");
        if (m_totpSecret.empty()) m_totpSecret = lookup("totpSecret");
        m_lastCredentialError.clear();
    }

    setCredentials(std::move(creds));

    angelone::AngelOneRest::Endpoints ep;
    ep.restBaseUrl = restBase.empty() ? m_config.restBaseUrl : restBase;
    ep.scripMasterUrl = scripUrl.empty() ? m_config.scripMasterUrl : scripUrl;
    m_rest.setEndpoints(std::move(ep));
    if (!wsUrl.empty()) m_config.webSocketUrl = wsUrl;
    if (!localIp.empty()) { m_config.clientLocalIp = localIp; m_rest.clientLocalIp = localIp; }
    if (!publicIp.empty()) { m_config.clientPublicIp = publicIp; m_rest.clientPublicIp = publicIp; }
    if (!mac.empty()) { m_config.macAddress = mac; m_rest.macAddress = mac; }
    if (!defaultExchange.empty()) m_config.defaultExchange = defaultExchange;
    return true;
}

bool AngelOneAdapter::connectWithCredentials(std::string_view json, std::string& error) {
    if (!loadCredentialsFromJson(json)) {
        error = lastCredentialError();
        return false;
    }
    if (!connect()) {
        error = lastCredentialError();
        if (error.empty()) error = "Angel One authentication failed.";
        return false;
    }
    error.clear();
    return true;
}

bool AngelOneAdapter::connect() {
    if (m_shutdown.load()) return false;
    auto creds = credentials();
    if (creds.jwtToken.empty() || creds.feedToken.empty()) {
        std::string password;
        std::string totpSecret;
        {
            std::lock_guard lock(m_credMutex);
            password = m_password;
            totpSecret = m_totpSecret;
        }
        if (password.empty() || creds.clientCode.empty()) {
            wipeSecret(password);
            wipeSecret(totpSecret);
            std::lock_guard lock(m_credMutex);
            if (m_lastCredentialError.empty())
                m_lastCredentialError = "no jwt/feed token and no password configured for login";
            return false;
        }
        std::string totp;
        std::string totpError;
        if(!common::generateTotp(totpSecret,totp,totpError)) {
            wipeSecret(password);
            wipeSecret(totpSecret);
            std::lock_guard lock(m_credMutex);
            m_lastCredentialError=std::move(totpError);
            return false;
        }
        const bool ok = loginWithPassword(creds.clientCode, password, totp);
        wipeSecret(password);
        wipeSecret(totp);
        wipeSecret(totpSecret);
        if (!ok) {
            std::lock_guard lock(m_credMutex);
            if (m_lastCredentialError.empty()) m_lastCredentialError = "login failed (check credentials/TOTP)";
            return false;
        }
        std::lock_guard lock(m_credMutex);
        wipeSecret(m_password);
        wipeSecret(m_totpSecret);
    }
    // The transport opens on demand; start it now only if subscriptions exist.
    if (hasActiveSubscriptions()) ensureWebSocket();
    return true;
}

void AngelOneAdapter::disconnect() noexcept {
    try { stopWebSocket(); } catch (...) {}
}

// ---------------------------------------------------------------------------
// Instrument registry
// ---------------------------------------------------------------------------

AngelOneAdapter::TokenInfo AngelOneAdapter::makeTokenInfo(
    const vc::Instrument& instrument, int exchangeType, const std::string& token) const {
    TokenInfo info;
    info.exchangeType = exchangeType;
    info.token = token;
    info.exchange = angelone::exchangeInfo(
        instrument.exchange.empty() ? m_config.defaultExchange : instrument.exchange).restSegment;
    info.symbol = instrument.symbol;
    info.name = instrument.name;
    info.instrument = instrument;
    auto opt = angelone::parseOptionSymbol(instrument.symbol);
    info.isOption = opt.isOption || angelone::isOptionInstrumentType(instrument.name);
    info.right = opt.right;
    info.strike = opt.strike;
    info.expiryNs = opt.expiryNs;
    info.underlying = !opt.underlying.empty() ? opt.underlying : instrument.name;
    info.underlyingKey = !info.underlying.empty() ? (info.exchange + ":" + info.underlying) : instrument.cacheKey();
    return info;
}

void AngelOneAdapter::registerInstrument(const vc::Instrument& instrument) {
    if (instrument.symbol.empty() && instrument.id.empty()) return;
    const int exchangeType = angelone::exchangeInfo(exchangeOf(instrument, m_config.defaultExchange)).webSocketType;
    std::lock_guard lock(m_mutex);
    if (!instrument.symbol.empty()) {
        m_symbolToToken[symbolKey(exchangeOf(instrument, m_config.defaultExchange), instrument.symbol)] = instrument.id;
    }
    if (!instrument.id.empty()) {
        const std::string key = tokenKey(exchangeType, instrument.id);
        m_tokenRegistry[key] = std::make_shared<const TokenInfo>(
            makeTokenInfo(instrument, exchangeType, instrument.id));
    }
}

std::shared_ptr<const AngelOneAdapter::TokenInfo> AngelOneAdapter::findTokenInfo(const std::string& key) const {
    auto it = m_tokenRegistry.find(key);
    return it == m_tokenRegistry.end() ? nullptr : it->second;
}

std::string AngelOneAdapter::lookupTokenLocal(std::string_view exchange, std::string_view symbol) const {
    if (symbol.empty()) return {};
    const std::string key = symbolKey(angelone::canonicalExchange(exchange), symbol);
    std::lock_guard lock(m_mutex);
    const auto it = m_symbolToToken.find(key);
    return it == m_symbolToToken.end() ? std::string() : it->second;
}

bool AngelOneAdapter::hasActiveSubscriptions() const {
    std::lock_guard lock(m_mutex);
    for (const auto& [key, gens] : m_tokenToGenerations) {
        (void)key;
        if (!gens.empty()) return true;
    }
    return false;
}

std::optional<vc::Instrument> AngelOneAdapter::lookupInstrument(const std::string& exchange, const std::string& symbol) {
    const std::string exch = angelone::canonicalExchange(exchange.empty() ? m_config.defaultExchange : exchange);
    std::string outExch, outSymbol, token;
    if (!m_rest.searchScrip(exch, symbol, outExch, outSymbol, token, [this] { return m_shutdown.load(); }))
        return std::nullopt;
    vc::Instrument instrument;
    instrument.id = token;
    instrument.symbol = outSymbol;
    instrument.name = symbol;
    instrument.exchange = outExch;
    instrument.supportsOptions = angelone::parseOptionSymbol(outSymbol).isOption;
    registerInstrument(instrument);
    return instrument;
}

std::vector<vc::Instrument> AngelOneAdapter::instruments() const {
    std::lock_guard lock(m_mutex);
    return m_scripCatalog;
}

std::vector<vc::Instrument> AngelOneAdapter::chartInstruments() {
    if (instruments().empty()) refreshInstrumentCatalog();
    auto catalog = instruments();
    std::erase_if(catalog, [](const vc::Instrument& instrument) {
        // Keep tradable cash instruments and indices in the chart picker;
        // option contracts are searchable through the option tools.
        return instrument.exchange == "NFO" || instrument.exchange == "BFO" ||
               instrument.supportsOptions;
    });
    return catalog;
}

std::size_t AngelOneAdapter::refreshInstrumentCatalog() {
    if (m_shutdown.load()) return 0;
    {
        std::unique_lock lock(m_catalogLoadMutex);
        if (m_catalogAttempted) return instruments().size();
        if (m_catalogLoading) {
            m_catalogLoadCv.wait(lock, [this] { return !m_catalogLoading || m_shutdown.load(); });
            return instruments().size();
        }
        m_catalogLoading = true;
    }
    std::size_t count = 0;
    try { count = downloadInstrumentCatalog(); } catch (...) {}
    {
        std::lock_guard lock(m_catalogLoadMutex);
        m_catalogAttempted = true;
        m_catalogLoading = false;
    }
    m_catalogLoadCv.notify_all();
    return count;
}

std::size_t AngelOneAdapter::downloadInstrumentCatalog() {
    if (m_shutdown.load()) return 0;
    const auto parseMaster=[](std::string_view body,std::vector<vc::Instrument>& parsed) {
        parsed.clear();
        try {
            auto j=nlohmann::json::parse(body.begin(),body.end());
            if(!j.is_array()) return false;
            parsed.reserve(j.size());
            for(const auto& item:j) {
                try {
                    if(!item.is_object()) continue;
                    vc::Instrument instrument;
                    instrument.id=item.value("token",std::string());
                    instrument.symbol=item.value("symbol",std::string());
                    instrument.name=item.value("name",std::string());
                    instrument.exchange=item.value("exch_seg",std::string());
                    const std::string lotSizeText=item.contains("lotsize")
                        ?(item["lotsize"].is_string()?item["lotsize"].get<std::string>():item["lotsize"].dump())
                        :"1";
                    try {
                        const double lotSize=std::stod(lotSizeText);
                        if(std::isfinite(lotSize) && lotSize>0.0) instrument.contractMultiplier=lotSize;
                    } catch (...) {}
                    const std::string instrumentType=item.value("instrumenttype",std::string());
                    instrument.isIndex=(instrumentType=="AMXIDX" || instrumentType=="INDEX");
                    if(instrument.symbol.empty() || instrument.id.empty()) continue;
                    bool symbolOption=false;
                    if(instrument.symbol.size()>=4) {
                        const char a=static_cast<char>(std::toupper(
                            static_cast<unsigned char>(instrument.symbol[instrument.symbol.size()-2])));
                        const char b=static_cast<char>(std::toupper(
                            static_cast<unsigned char>(instrument.symbol[instrument.symbol.size()-1])));
                        if((a=='C' && b=='E') || (a=='P' && b=='E'))
                            symbolOption=angelone::parseOptionSymbol(instrument.symbol).isOption;
                    }
                    instrument.supportsOptions=symbolOption || angelone::isOptionInstrumentType(instrumentType);
                    parsed.push_back(std::move(instrument));
                } catch (...) { continue; }
            }
        } catch (...) { return false; }
        return !parsed.empty();
    };

    std::vector<vc::Instrument> parsed;
    std::string masterBody;
    bool fromCache=false;
    if(auto cached=BrokerInstrumentMasterCache::loadFresh(brokerId())) {
        masterBody=std::move(*cached);
        fromCache=parseMaster(masterBody,parsed);
        if(!fromCache) {
            BrokerInstrumentMasterCache::discard(brokerId());
            masterBody.clear();
        }
    }
    if(!fromCache) {
        auto resp=m_rest.getScripMaster([this] { return m_shutdown.load(); },
                                        m_config.scripMasterTimeoutSeconds);
        if(resp.error.empty() && resp.status>=200 && resp.status<300 && !resp.body.empty()) {
            masterBody=std::move(resp.body);
            if(!parseMaster(masterBody,parsed)) {
                parsed.clear();
                masterBody.clear();
            } else {
                (void)BrokerInstrumentMasterCache::store(brokerId(),masterBody);
            }
        }
        if(parsed.empty()) {
            // Keep the application usable offline if a daily refresh fails.
            if(auto stale=BrokerInstrumentMasterCache::loadMostRecent(brokerId()))
                (void)parseMaster(*stale,parsed);
        }
    }
    if(parsed.empty()) return 0;

    std::lock_guard lock(m_mutex);
    m_scripCatalog = std::move(parsed);
    m_symbolToToken.clear();
    m_symbolToToken.reserve(m_scripCatalog.size());
    for (const auto& instrument : m_scripCatalog) {
        if (instrument.symbol.empty() || instrument.id.empty()) continue;
        m_symbolToToken[symbolKey(instrument.exchange, instrument.symbol)] = instrument.id;
    }
    return m_scripCatalog.size();
}

void AngelOneAdapter::requestOptionInstruments(
    const std::vector<vc::Instrument>& underlyings, OptionInstrumentsCallback callback) {
    if (m_shutdown.load() || !callback) return;
    auto task = [this, underlyings, callback = std::move(callback)]() mutable {
        if (m_shutdown.load()) return;
        if (instruments().empty() && refreshInstrumentCatalog() == 0) {
            callback({});
            return;
        }

        std::unordered_map<std::string, vc::Instrument> requested;
        {
            std::lock_guard lock(m_mutex);
            for (const auto& underlying : underlyings) {
                const std::string symbol = optionUnderlyingSymbol(underlying.symbol);
                const std::string root = symbolKey({}, symbol);
                const auto found = requested.find(root);
                if (found == requested.end() ||
                    (found->second.exchange != "NSE" && underlying.exchange == "NSE"))
                    requested[root] = underlying;
            }
            // Option symbols omit the instrument-master -EQ suffix. Prefer
            // NSE cash keys when matching a root because single-stock F&O
            // contracts are listed in NFO, even if the visible chart is BSE.
            for (const auto& [root, underlying] : requested) {
                m_optionUnderlyingKeys[root] = underlying.cacheKey();
                m_optionUnderlyingKeys[symbolKey({}, underlying.symbol)] = underlying.cacheKey();
            }
        }

        std::vector<vc::brokers::OptionInstrument> result;
        for (const auto& instrument : instruments()) {
            if (!instrument.supportsOptions) continue;
            const auto parsed = angelone::parseOptionSymbol(instrument.symbol);
            if (!parsed.isOption || !parsed.expiryNs) continue;
            const auto match = requested.find(symbolKey({}, optionUnderlyingSymbol(parsed.underlying)));
            if (match == requested.end()) continue;
            const std::string wantedSegment = angelone::exchangeInfo(match->second.exchange).restSegment == "BSE"
                ? "BFO" : "NFO";
            if (angelone::exchangeInfo(instrument.exchange).restSegment != wantedSegment) continue;
            result.push_back({instrument, match->second, *parsed.expiryNs, parsed.strike, parsed.right,
                              instrument.contractMultiplier});
        }
        if (!m_shutdown.load()) callback(std::move(result));
    };
    {
        std::lock_guard lock(m_restMutex);
        if (m_restStop) return;
        m_restQueue.push_back(std::move(task));
    }
    m_restCv.notify_one();
}

void AngelOneAdapter::requestRestLiveQuotes(
    std::vector<vc::Instrument> instruments, RestLiveQuotesCallback callback) {
    if (m_shutdown.load() || !callback || instruments.empty()) return;
    auto task = [this, instruments = std::move(instruments), callback = std::move(callback)]() mutable {
        if (m_shutdown.load()) return;
        {
            std::ostringstream line;
            line << '[' << localTimestamp() << "] [AngelOne] REST LTP poll symbols ("
                 << instruments.size() << "): ";
            for (std::size_t i = 0; i < instruments.size(); ++i) {
                if (i) line << ", ";
                line << instruments[i].exchange << ':' << instruments[i].symbol;
            }
            std::cerr << line.str() << '\n' << std::flush;
        }
        std::unordered_map<std::string, vc::Instrument> byToken;
        std::unordered_map<std::string, std::vector<std::string>> tokensByExchange;
        for (const auto& instrument : instruments) {
            const std::string exchange = angelone::canonicalExchange(
                instrument.exchange.empty() ? m_config.defaultExchange : instrument.exchange);
            std::string token = instrument.id;
            if (token.empty()) token = lookupTokenLocal(exchange, instrument.symbol);
            if (token.empty()) continue;
            byToken.emplace(tokenKey(angelone::exchangeInfo(exchange).webSocketType, token), instrument);
            auto& tokens = tokensByExchange[exchange];
            if (std::find(tokens.begin(), tokens.end(), token) == tokens.end()) tokens.push_back(std::move(token));
        }
        if (tokensByExchange.empty()) {
            callback({});
            return;
        }

        std::vector<std::pair<std::string, std::vector<std::string>>> exchangeTokens;
        exchangeTokens.reserve(tokensByExchange.size());
        for (auto& entry : tokensByExchange) exchangeTokens.push_back(std::move(entry));
        if (!m_restQuoteLimiter.acquire([this] { return m_restStop || m_shutdown.load(); })) return;
        const auto response = m_rest.marketQuote("LTP", exchangeTokens,
            [this] { return m_shutdown.load(); });
        if (m_shutdown.load()) return;
        if (!response.error.empty() || response.status < 200 || response.status >= 300) {
            std::cerr << "[quote] Angel One LTP request failed: HTTP " << response.status;
            if (!response.error.empty()) std::cerr << " " << response.error;
            std::cerr << '\n';
            callback({});
            return;
        }

        std::vector<RestLiveQuote> quotes;
        try {
            const auto document = nlohmann::json::parse(response.body);
            const auto& data = document.at("data");
            const auto& fetched = data.at("fetched");
            if (fetched.is_array()) {
                quotes.reserve(fetched.size());
                for (const auto& row : fetched) {
                    const std::string exchange = angelone::canonicalExchange(
                        jsonText(row, "exchange", m_config.defaultExchange));
                    const std::string token = jsonText(row, "symbolToken",
                        jsonText(row, "symboltoken"));
                    const auto ltp = jsonOptDouble(row, "ltp");
                    if (!ltp || !std::isfinite(*ltp) || *ltp <= 0.0) continue;
                    const auto instrument = byToken.find(tokenKey(
                        angelone::exchangeInfo(exchange).webSocketType, token));
                    if (instrument == byToken.end()) continue;
                    vc::Tick tick;
                    tick.timestamp = nowNs();
                    tick.price = *ltp;
                    if (const auto close = jsonOptDouble(row, "close")) tick.previousClose = *close;
                    quotes.push_back({instrument->second, tick});
                }
            }
        } catch (const std::exception& error) {
            std::cerr << "[quote] Angel One returned an invalid LTP response: " << error.what() << '\n';
        }
        if (!m_shutdown.load()) callback(std::move(quotes));
    };
    {
        std::lock_guard lock(m_restMutex);
        if (m_restStop) return;
        m_restQueue.push_back(std::move(task));
    }
    m_restCv.notify_one();
}

void AngelOneAdapter::requestOptionGreeks(const vc::Instrument& underlying, vc::TimestampNs expiry) {
    if (underlying.symbol.empty() || expiry <= 0 || m_shutdown.load()) return;
    const std::string underlyingKey = underlying.cacheKey();
    const std::string apiUnderlying = optionUnderlyingSymbol(underlying.symbol);
    requestOptionGreeks(apiUnderlying, angelone::formatExpiryAngelOne(expiry), underlyingKey);
}

// ---------------------------------------------------------------------------
// requestHistory
// ---------------------------------------------------------------------------

void AngelOneAdapter::requestHistory(const vc::MarketHistoryRequest& request, HistoryCallback callback) {
    if (m_shutdown.load() || !callback) return;
    const std::uint64_t generation = request.generation;
    vc::MarketHistoryRequest copy = request;
    const std::string exchange = copy.instrument.exchange.empty()
        ? m_config.defaultExchange : copy.instrument.exchange;
    const std::string symbol = copy.instrument.symbol.empty() ? copy.symbol : copy.instrument.symbol;
    std::cerr << '[' << localTimestamp() << "] [AngelOne] History queued " << exchange << ':' << symbol
              << " timeframe=" << copy.timeframe.secondsCount() << "s generation=" << generation
              << '\n' << std::flush;
    {
        std::lock_guard historyLock(m_historyMutex);
        if (m_historyStop) return;
        {
            std::lock_guard lock(m_mutex);
            m_cancelledGenerations.erase(generation);
            ++m_pendingHistory[generation];
        }
        m_historyQueue.push_back(HistoryJob{std::move(copy), std::move(callback)});
    }
    m_historyCv.notify_one();
}

void AngelOneAdapter::historyWorker() {
    for (;;) {
        HistoryJob job;
        {
            std::unique_lock lock(m_historyMutex);
            m_historyCv.wait(lock, [&] { return m_historyStop || !m_historyQueue.empty(); });
            if (m_historyStop && m_historyQueue.empty()) return;
            if (m_historyQueue.empty()) continue;
            job = std::move(m_historyQueue.front());
            m_historyQueue.pop_front();
        }
        if (m_shutdown.load()) return;
        runHistory(std::move(job));
    }
}

bool AngelOneAdapter::cancelled(std::uint64_t generation) const {
    std::lock_guard lock(m_mutex);
    return m_cancelledGenerations.count(generation) != 0;
}

void AngelOneAdapter::finishHistory(std::uint64_t generation) noexcept {
    try {
        std::lock_guard lock(m_mutex);
        const auto it = m_pendingHistory.find(generation);
        if (it != m_pendingHistory.end()) {
            if (it->second > 1) --it->second;
            else m_pendingHistory.erase(it);
        }
        // Keep cancellation only while work can still observe it; otherwise the
        // set would grow with every chart generation for the process lifetime.
        if (m_pendingHistory.find(generation) == m_pendingHistory.end() &&
            m_subscriptions.find(generation) == m_subscriptions.end()) {
            m_cancelledGenerations.erase(generation);
        }
    } catch (...) {
    }
}

bool AngelOneAdapter::throttleCandleRequest(std::uint64_t generation) {
    return m_candleLimiter.acquire([this, generation] {
        return m_shutdown.load() || cancelled(generation);
    });
}

void AngelOneAdapter::runHistory(HistoryJob job) {
    const std::uint64_t generation = job.request.generation;
    const vc::MarketHistoryRequest request = job.request;
    const HistoryFinish finishGuard{*this, generation};

    const auto deliver = [&](vc::MarketHistory history) {
        if (m_shutdown.load() || !m_acceptingCallbacks.load()) return;
        if (cancelled(generation)) return;
        if (!job.callback) return;
        job.callback(generation, std::move(history));
    };

    if (cancelled(generation)) return;

    vc::MarketHistory result;
    result.success = false;

    try {
        vc::Instrument instrument = request.instrument;
        if (instrument.symbol.empty() && !request.symbol.empty()) instrument.symbol = request.symbol;
        if (instrument.exchange.empty()) instrument.exchange = m_config.defaultExchange;
        const std::string exchange = exchangeOf(instrument, m_config.defaultExchange);

        // Instrument token: prefer Instrument::id; else a local scrip-master hit;
        // else numeric symbol; else libcurl searchScrip.
        std::string token = instrument.id;
        if (token.empty() && allDigits(instrument.symbol)) token = instrument.symbol;
        if (token.empty()) token = lookupTokenLocal(exchange, instrument.symbol);
        // Resolve from the full scrip master first on this worker. This avoids
        // an ambiguous/partial searchScrip match during terminal startup while
        // keeping the network fetch off the chart and shared across workers.
        if (token.empty()) {
            if (refreshInstrumentCatalog() == 0 && !cancelled(generation)) {
                std::cerr << "[history] instrument catalog could not be loaded while resolving "
                          << exchange << ':' << instrument.symbol << ".\n";
            }
            token = lookupTokenLocal(exchange, instrument.symbol);
        }
        if (token.empty()) {
            std::string outExch, outSymbol;
            std::string found, searchError;
            if (m_rest.searchScrip(exchange, instrument.symbol, outExch, outSymbol, found,
                    [this, generation] { return m_shutdown.load() || cancelled(generation); }, &searchError))
                token = found;
            else if (!searchError.empty() && !cancelled(generation))
                std::cerr << "[history] searchScrip failed for " << exchange << ':'
                          << instrument.symbol << ": " << searchError << '\n';
        }
        if (token.empty()) {
            std::cerr << "[history] no instrument token for " << exchange << ':'
                      << instrument.symbol << " (generation " << generation
                      << "); scrip master/searchScrip did not resolve it.\n";
            deliver(result);
            return;
        }

        const std::int64_t tfSeconds = request.timeframe.secondsCount();
        auto choice = angelone::chooseCandleInterval(tfSeconds);
        if (!choice) {
            std::cerr << "[history] unsupported timeframe " << tfSeconds
                      << " seconds for " << exchange << ':' << instrument.symbol
                      << " (generation " << generation << ").\n";
            deliver(result);
            return;
        }

        const std::int64_t toNs = nowNs();
        std::int64_t fromNs;
        if (request.afterTime) {
            fromNs = *request.afterTime; // inclusive boundary
        } else {
            const std::int64_t safeMaxDays = safeHistoryRangeDays(choice->interval);
            const std::int64_t configuredDays = m_config.historyMaxDaysDefault > 0
                ? m_config.historyMaxDaysDefault : safeMaxDays;
            const std::int64_t windowDays = std::min(configuredDays, safeMaxDays);
            fromNs = toNs - windowDays * 86400LL * angelone::kNsPerSecond;
        }
        if (fromNs > toNs) fromNs = toNs;

        std::vector<vc::Candle> raw;
        bool retryable = true;
        if (!fetchCandlesChunked(request, exchange, token, choice->interval, fromNs, toNs,
                                 generation, raw, retryable)) {
            result.retryable = retryable;
            deliver(result); return;
        }
        if (m_shutdown.load() || cancelled(generation)) return;

        common::sortAndDedupeCandles(raw);
        std::vector<vc::Candle> candles = std::move(raw);
        if (!choice->native)
            common::rebucketCandles(candles, tfSeconds * angelone::kNsPerSecond);
        if (request.afterTime)
            common::filterCandlesFrom(candles, *request.afterTime);

        result.candles = std::move(candles);
        result.success = true;
        if (result.candles.empty()) {
            std::cerr << "[history] no candles returned for " << exchange << ':'
                      << instrument.symbol << " (" << choice->interval.name << ", generation "
                      << generation << "). Check the requested date range, session, and token.\n";
        }
        deliver(std::move(result));
    } catch (const std::exception& error) {
        std::cerr << "[history] exception for " << request.instrument.exchange << ':'
                  << (request.instrument.symbol.empty() ? request.symbol : request.instrument.symbol)
                  << " (generation " << generation << "): " << error.what() << '\n';
        vc::MarketHistory failure; failure.success = false;
        deliver(std::move(failure));
    } catch (...) {
        std::cerr << "[history] unknown exception (generation " << generation << ").\n";
        vc::MarketHistory failure; failure.success = false;
        deliver(std::move(failure));
    }
}

bool AngelOneAdapter::fetchCandlesChunked(const vc::MarketHistoryRequest& request,
                                          const std::string& exchange, const std::string& token,
                                          const angelone::CandleInterval& interval,
                                          std::int64_t fromNs, std::int64_t toNs,
                                          std::uint64_t generation,
                                          std::vector<vc::Candle>& out,
                                          bool& retryable) {
    retryable = true;
    const std::int64_t chunkNs = static_cast<std::int64_t>(safeHistoryRangeDays(interval))
        * 86400LL * angelone::kNsPerSecond;
    const std::string intervalName = interval.name;
    common::HistoryChunker chunker(fromNs, toNs, chunkNs);
    common::TimeRange range;
    while (chunker.next(range)) {
        if (m_shutdown.load() || cancelled(generation)) return false;
        const std::string fromIst = angelone::formatIstDateTime(range.beginNs);
        const std::string toIst = angelone::formatIstDateTime(range.endNs);
        bool ok = false;
        std::string error;
        for (int attempt = 0; attempt < 2; ++attempt) {
            if (!throttleCandleRequest(generation)) return false;
            error.clear();
            std::cerr << '[' << localTimestamp() << "] [AngelOne] REST getCandleData "
                      << exchange << ':' << (request.instrument.symbol.empty()
                          ? request.symbol : request.instrument.symbol)
                      << " token=" << token << " generation=" << generation
                      << " attempt=" << (attempt + 1) << '\n' << std::flush;
            ok = m_rest.getCandleData(exchange, token, intervalName, fromIst, toIst, out,
                [this, generation] { return m_shutdown.load() || cancelled(generation); }, &error);
            if (ok) break;

            std::string normalizedError = error;
            std::transform(normalizedError.begin(), normalizedError.end(), normalizedError.begin(),
                [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            const bool rateLimited = normalizedError.find("exceeding access rate") != std::string::npos ||
                normalizedError.find("too many requests") != std::string::npos ||
                normalizedError.find("ab1021") != std::string::npos;
            if (!rateLimited || m_shutdown.load() || cancelled(generation)) break;

            std::cerr << '[' << localTimestamp()
                      << "] [AngelOne] History request was rate-limited; retrying immediately once.\n"
                      << std::flush;
        }
        if (!ok) {
            if (!m_shutdown.load() && !cancelled(generation)) {
                const std::string symbol = request.instrument.symbol.empty()
                    ? request.symbol : request.instrument.symbol;
                std::cerr << "[history] Angel One request failed for " << exchange << ':'
                          << symbol << " token=" << token << " interval=" << intervalName
                          << " range=" << fromIst << " to " << toIst << " (generation "
                          << generation << "): " << (error.empty() ? "unknown REST error" : error)
                          << '\n';
            }
            return false;
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// Live subscriptions
// ---------------------------------------------------------------------------

void AngelOneAdapter::subscribeLive(const std::string& symbol, std::uint64_t generation, LiveCallback callback) {
    vc::Instrument instrument;
    instrument.symbol = symbol;
    instrument.exchange = m_config.defaultExchange;
    if (allDigits(symbol)) instrument.id = symbol; // numeric symbol == symboltoken
    subscribeInternal(instrument, generation, std::move(callback));
}

void AngelOneAdapter::subscribeLive(const vc::Instrument& instrument, std::uint64_t generation, LiveCallback callback) {
    subscribeInternal(instrument, generation, std::move(callback));
}

void AngelOneAdapter::subscribeInternal(const vc::Instrument& instrument, std::uint64_t generation, LiveCallback callback) {
    if (m_shutdown.load() || !callback) return;

    auto sub = std::make_shared<Subscription>();
    sub->generation = generation;
    sub->instrument = instrument;
    sub->callback = std::move(callback);
    sub->exchangeType = angelone::exchangeInfo(exchangeOf(instrument, m_config.defaultExchange)).webSocketType;

    removeLiveSubscription(generation); // replace any existing live subscription
    { std::lock_guard lock(m_mutex); m_cancelledGenerations.erase(generation); }

    const std::string token = instrument.id;
    const int exchangeType = sub->exchangeType;
    { std::lock_guard lock(m_mutex); m_subscriptions[generation] = sub; }

    if (!token.empty()) finalizeToken(sub, token, exchangeType);
    else resolveTokenAsync(sub);
}

void AngelOneAdapter::resolveTokenAsync(std::shared_ptr<Subscription> sub) {
    auto task = [this, sub]() mutable {
        if (m_shutdown.load() || !sub->active.load()) return;
        const std::string token = resolveTokenBlocking(sub->instrument);
        if (token.empty()) {
            std::cerr << '[' << localTimestamp() << "] [AngelOne] WebSocket token resolution failed for "
                      << exchangeOf(sub->instrument, m_config.defaultExchange) << ':'
                      << sub->instrument.symbol << '\n' << std::flush;
            return;
        }
        const int exchangeType = sub->exchangeType;
        {
            std::lock_guard lock(m_mutex);
            if (m_shutdown.load() || !sub->active.load()) return;
            auto it = m_subscriptions.find(sub->generation);
            if (it == m_subscriptions.end() || it->second != sub) return;
        }
        finalizeToken(sub, token, exchangeType);
    };
    { std::lock_guard lock(m_restMutex); if (m_restStop) return; m_restQueue.push_back(std::move(task)); }
    m_restCv.notify_one();
}

std::string AngelOneAdapter::resolveTokenBlocking(const vc::Instrument& instrument) {
    if (!instrument.id.empty()) return instrument.id;
    if (allDigits(instrument.symbol)) return instrument.symbol;
    const std::string exchange = exchangeOf(instrument, m_config.defaultExchange);
    if (const std::string local = lookupTokenLocal(exchange, instrument.symbol); !local.empty())
        return local;
    std::string outExch, outSymbol, token;
    if (m_rest.searchScrip(exchange, instrument.symbol, outExch, outSymbol, token,
            [this] { return m_shutdown.load(); }))
        return token;
    return {};
}

void AngelOneAdapter::finalizeToken(std::shared_ptr<Subscription> sub, std::string token, int exchangeType) {
    if (m_shutdown.load() || !sub->active.load()) return;
    const std::string key = tokenKey(exchangeType, token);
    {
        std::lock_guard lock(m_mutex);
        auto it = m_subscriptions.find(sub->generation);
        if (it == m_subscriptions.end() || it->second != sub || !sub->active.load() || m_shutdown.load()) return;
        if (!m_tokenToGenerations.contains(key) &&
            m_tokenToGenerations.size() >= m_config.maxWebSocketTokens) {
            sub->active.store(false);
            m_subscriptions.erase(it);
            return;
        }
        sub->token = token;
        sub->exchangeType = exchangeType;
        sub->key = key;
        m_tokenRegistry[key] = std::make_shared<const TokenInfo>(
            makeTokenInfo(sub->instrument, exchangeType, token));
        m_tokenToGenerations[key].insert(sub->generation);
    }
    wsSendSubscribe(key, exchangeType, token, true);
    vc::Instrument loggedInstrument = sub->instrument;
    std::cerr << '[' << localTimestamp() << "] [AngelOne] WebSocket subscribe "
              << loggedInstrument.exchange << ':' << loggedInstrument.symbol
              << " token=" << token << '\n' << std::flush;
}

std::size_t AngelOneAdapter::availableLiveSubscriptionSlots() const noexcept {
    try {
        std::lock_guard lock(m_mutex);
        const auto limit = m_config.maxWebSocketTokens;
        const auto used = m_tokenToGenerations.size();
        return used >= limit ? 0 : limit - used;
    } catch (...) { return 0; }
}

void AngelOneAdapter::dropTokenRef(const std::string& key, std::uint64_t generation) {
    bool lastRemoved = false;
    int exchangeType = 1;
    std::string token;
    std::string symbolLabel = key;
    {
        std::lock_guard lock(m_mutex);
        if (const auto info = m_tokenRegistry.find(key);
            info != m_tokenRegistry.end() && info->second)
            symbolLabel = info->second->exchange + ":" + info->second->symbol;
        auto it = m_tokenToGenerations.find(key);
        if (it != m_tokenToGenerations.end()) {
            it->second.erase(generation);
            if (it->second.empty()) {
                m_tokenToGenerations.erase(it);
                lastRemoved = true;
                const std::size_t colon = key.find(':');
                if (colon != std::string::npos) {
                    try { exchangeType = std::stoi(key.substr(0, colon)); } catch (...) { exchangeType = 1; }
                    token = key.substr(colon + 1);
                }
            }
        }
    }
    if (lastRemoved) {
        wsSendSubscribe(key, exchangeType, token, false);
        std::cerr << '[' << localTimestamp() << "] [AngelOne] WebSocket unsubscribe "
                  << symbolLabel << " token=" << token << '\n' << std::flush;
    }
}

void AngelOneAdapter::unsubscribe(std::uint64_t generation) noexcept {
    try {
        {
            std::lock_guard lock(m_mutex);
            const bool pendingHistory = m_pendingHistory.find(generation) != m_pendingHistory.end();
            if (pendingHistory) m_cancelledGenerations.insert(generation);
            else m_cancelledGenerations.erase(generation);
        }
        removeLiveSubscription(generation);
    } catch (...) {
    }
}

void AngelOneAdapter::removeLiveSubscription(std::uint64_t generation) noexcept {
    std::string key;
    try {
        {
            std::lock_guard lock(m_mutex);
            auto it = m_subscriptions.find(generation);
            if (it != m_subscriptions.end()) {
                if (it->second) {
                    it->second->active.store(false, std::memory_order_relaxed);
                    key = it->second->key;
                }
                m_subscriptions.erase(it);
            }
        }
        if (!key.empty()) dropTokenRef(key, generation);
    } catch (...) {
    }
}

// ---------------------------------------------------------------------------
// WebSocket
// ---------------------------------------------------------------------------

void AngelOneAdapter::ensureWebSocket() {
    std::lock_guard lock(m_wsMutex);
    if (m_wsStarted.load() || m_shutdown.load()) return;
    auto creds = m_rest.credentials();

    angelone::AngelOneWebSocket::Options opts;
    opts.url = m_config.webSocketUrl;
    opts.heartbeatSeconds = m_config.heartbeatSeconds;
    opts.connectTimeoutSeconds = m_config.webSocketConnectTimeoutSeconds;
    opts.reconnectInitialMs = m_config.reconnectInitialMs;
    opts.reconnectMaxMs = m_config.reconnectMaxMs;
    opts.tlsVerifyPeer = m_config.webSocketTlsVerifyPeer;
    opts.tlsCaPath = m_config.webSocketTlsCaPath;
    opts.headers = {
        {"Authorization", "Bearer " + creds.jwtToken},
        {"x-api-key", creds.apiKey},
        {"x-client-code", creds.clientCode},
        {"x-feed-token", creds.feedToken},
    };
    opts.resubscribe = [this] { return buildSubscribePayloads(); };
    m_ws.setOptions(std::move(opts));

    angelone::AngelOneWebSocket::Callbacks cb;
    cb.onOpen = [] {
        std::cerr << '[' << localTimestamp() << "] [AngelOne] WebSocket connected\n" << std::flush;
    };
    cb.onBinary = [this](std::span<const std::byte> data) { onWsBinary(data); };
    cb.onText = [this](std::string_view text) { onWsText(text); };
    cb.onError = [](std::string_view error) {
        std::cerr << '[' << localTimestamp() << "] [AngelOne] WebSocket error: "
                  << error << '\n' << std::flush;
    };
    cb.onClose = [] {
        std::cerr << '[' << localTimestamp() << "] [AngelOne] WebSocket connection attempt ended\n"
                  << std::flush;
    };
    cb.onState = [](vc::brokers::common::ConnectionState state) {
        std::cerr << '[' << localTimestamp() << "] [AngelOne] WebSocket state: "
                  << vc::brokers::common::connectionStateName(state) << '\n' << std::flush;
    };
    m_ws.setCallbacks(std::move(cb));

    m_wsStarted.store(true);
    m_ws.start();
}

void AngelOneAdapter::stopWebSocket() {
    std::lock_guard lock(m_wsMutex);
    m_ws.stop();
    m_wsStarted.store(false);
}

void AngelOneAdapter::wsSendSubscribe(const std::string& key, int exchangeType, const std::string& token, bool subscribe) {
    if (m_shutdown.load()) return;
    ensureWebSocket();
    std::string corr = std::to_string(m_correlationCounter.fetch_add(1) + 1);
    if (corr.size() < 10) corr.insert(corr.begin(), 10 - corr.size(), '0');
    std::vector<std::pair<int, std::vector<std::string>>> tokenList{{exchangeType, {token}}};
    const int action = subscribe ? 1 : 0; // official: 1 subscribe, 0 unsubscribe
    int mode = m_config.webSocketMode;
    if (mode == angelone::kSubscriptionModeLtp) {
        std::lock_guard lock(m_mutex);
        const auto info = m_tokenRegistry.find(key);
        if (info != m_tokenRegistry.end() && info->second && info->second->isOption)
            mode = angelone::kSubscriptionModeSnapQuote;
    }
    m_ws.send(wsPayload(corr, action, mode, tokenList));
}

std::vector<std::string> AngelOneAdapter::buildSubscribePayloads() const {
    std::unordered_map<int, std::unordered_map<int, std::vector<std::string>>> byModeAndExchange;
    {
        std::lock_guard lock(m_mutex);
        for (const auto& [key, gens] : m_tokenToGenerations) {
            if (gens.empty()) continue;
            const std::size_t colon = key.find(':');
            if (colon == std::string::npos) continue;
            int exchangeType = 1;
            try { exchangeType = std::stoi(key.substr(0, colon)); } catch (...) { exchangeType = 1; }
            int mode = m_config.webSocketMode;
            const auto info = m_tokenRegistry.find(key);
            if (mode == angelone::kSubscriptionModeLtp && info != m_tokenRegistry.end() &&
                info->second && info->second->isOption)
                mode = angelone::kSubscriptionModeSnapQuote;
            byModeAndExchange[mode][exchangeType].push_back(key.substr(colon + 1));
        }
    }
    std::vector<std::string> payloads;
    payloads.reserve(byModeAndExchange.size());
    for (auto& [mode, byExchange] : byModeAndExchange) {
        std::vector<std::pair<int, std::vector<std::string>>> tokenList;
        tokenList.reserve(byExchange.size());
        for (auto& [exchangeType, tokens] : byExchange)
            tokenList.emplace_back(exchangeType, std::move(tokens));
        std::string corr = std::to_string(m_correlationCounter.fetch_add(1) + 1);
        if (corr.size() < 10) corr.insert(corr.begin(), 10 - corr.size(), '0');
        payloads.push_back(wsPayload(corr, /*action=*/1, mode, tokenList));
    }
    return payloads;
}

void AngelOneAdapter::logLiveSubscriptionState(std::string_view context) const {
    std::vector<std::string> active;
    {
        std::lock_guard lock(m_mutex);
        active.reserve(m_tokenToGenerations.size());
        for (const auto& [key, generations] : m_tokenToGenerations) {
            if (generations.empty()) continue;
            const auto info = m_tokenRegistry.find(key);
            if (info != m_tokenRegistry.end() && info->second) {
                active.push_back(info->second->exchange + ":" + info->second->symbol +
                                 " [refs=" + std::to_string(generations.size()) + "]");
            } else {
                active.push_back(key + " [refs=" + std::to_string(generations.size()) + "]");
            }
        }
    }
    std::sort(active.begin(), active.end());
    std::ostringstream line;
    line << '[' << localTimestamp() << "] [AngelOne] WebSocket active symbols at "
         << context << " (" << active.size() << "): ";
    if (active.empty()) line << "<none>";
    else {
        for (std::size_t i = 0; i < active.size(); ++i) {
            if (i) line << ", ";
            line << active[i];
        }
    }
    std::cerr << line.str() << '\n' << std::flush;
}

void AngelOneAdapter::onWsText(std::string_view /*text*/) {}

void AngelOneAdapter::onWsBinary(std::span<const std::byte> data) {
    if (m_shutdown.load(std::memory_order_relaxed)) return;
    angelone::LivePacket pkt;
    if (!angelone::parseLivePacket(data, pkt)) return;

    // ---- Mode 4 depth-20 -------------------------------------------------
    if (pkt.subscriptionMode == angelone::kSubscriptionModeDepth20) {
        if (m_depthScratch.size() < 40) m_depthScratch.resize(40);
        const std::size_t n = angelone::parseDepth20Packet(data, m_depthScratch);
        if (n > 0) {
            m_depthBook.replace(std::span<const vc::MarketDepthLevel>(m_depthScratch.data(), n));
            publishDepth(m_depthBook.levels());
        }
        return;
    }

    // Reuse scratch buffers: no per-packet key/vector allocation.
    tokenKeyInto(m_keyScratch, pkt.exchangeType, pkt.token);

    m_subsScratch.clear();
    std::shared_ptr<const TokenInfo> info;
    std::string optionUnderlyingKey;
    {
        std::lock_guard lock(m_mutex);
        const auto it = m_tokenToGenerations.find(m_keyScratch);
        if (it != m_tokenToGenerations.end()) {
            m_subsScratch.reserve(it->second.size());
            for (std::uint64_t gen : it->second) {
                const auto sit = m_subscriptions.find(gen);
                if (sit != m_subscriptions.end() && sit->second &&
                    sit->second->active.load(std::memory_order_relaxed))
                    m_subsScratch.push_back(sit->second);
            }
        }
        info = findTokenInfo(m_keyScratch); // shared_ptr: no deep copy
        if (info && info->isOption) {
            const auto underlying = m_optionUnderlyingKeys.find(symbolKey({}, info->underlying));
            if (underlying != m_optionUnderlyingKeys.end()) optionUnderlyingKey = underlying->second;
        }
    }

    std::int64_t tsMs = pkt.exchangeTimestampMs;
    if (tsMs <= 0) tsMs = pkt.lastTradedTimestampMs;
    const std::int64_t tsNs = tsMs > 0 ? angelone::msToNs(tsMs) : nowNs();

    // Publish this option contract's current best quote before its trade
    // callback so the host can classify a print against the same snapshot.
    if (pkt.subscriptionMode == angelone::kSubscriptionModeSnapQuote && info && info->isOption) {
        vc::OptionQuoteUpdate update;
        update.contract.underlying = !optionUnderlyingKey.empty() ? optionUnderlyingKey
            : (!info->underlyingKey.empty() ? info->underlyingKey
            : (!info->underlying.empty() ? info->underlying : info->symbol));
        update.contract.expiry = info->expiryNs.value_or(0);
        update.contract.strikePrice = info->strike;
        update.contract.right = info->right;
        update.timestamp = tsNs;
        if (pkt.hasLastTradedPrice) update.ltp = pkt.lastTradedPrice;
        if (pkt.hasOpenInterest) update.openInterest = static_cast<double>(pkt.openInterest);
        if (pkt.hasBestFive && pkt.bestBidCount > 0 && pkt.bestBids[0].price > 0.0)
            update.bid = pkt.bestBids[0].price;
        if (pkt.hasBestFive && pkt.bestAskCount > 0 && pkt.bestAsks[0].price > 0.0)
            update.ask = pkt.bestAsks[0].price;
        publishOptionQuote(update);
    }

    // ---- Live trade tick -------------------------------------------------
    if (!m_subsScratch.empty() && pkt.hasLastTradedPrice) {
        vc::Tick tick;
        const std::int64_t optionTradeTimestampMs = info && info->isOption ? pkt.lastTradedTimestampMs : 0;
        const std::int64_t tradeTimestampMs = optionTradeTimestampMs > 0 ? optionTradeTimestampMs : tsMs;
        tick.timestamp = tradeTimestampMs > 0 ? angelone::msToNs(tradeTimestampMs) : nowNs();
        tick.price = pkt.lastTradedPrice;
        tick.quantity = pkt.hasLastTradedQuantity ? static_cast<double>(pkt.lastTradedQuantity) : 0.0;
        tick.sequence = pkt.sequenceNumber > 0 ? static_cast<std::uint64_t>(pkt.sequenceNumber) : 0;
        if (pkt.hasBestFive && pkt.bestBidCount > 0) tick.bid = pkt.bestBids[0].price;
        if (pkt.hasBestFive && pkt.bestAskCount > 0) tick.ask = pkt.bestAsks[0].price;
        if (pkt.hasDayOhlc && pkt.closePrice > 0.0) tick.previousClose = pkt.closePrice;

        bool optionTradeChanged = false;
        double optionTradeQuantity = 0.0;
        for (auto& sub : m_subsScratch) {
            const bool changed = info && info->isOption
                ? (!sub->hasLastSequence || sub->lastPrice != pkt.lastTradedPrice ||
                   sub->lastVolume != pkt.volumeTradedToday || sub->lastQuantity != pkt.lastTradedQuantity ||
                   sub->lastTimestampMs != optionTradeTimestampMs)
                : (!sub->hasLastSequence || sub->lastSequence != pkt.sequenceNumber ||
                   sub->lastPrice != pkt.lastTradedPrice || sub->lastVolume != pkt.volumeTradedToday ||
                   sub->lastQuantity != pkt.lastTradedQuantity || sub->lastTimestampMs != pkt.exchangeTimestampMs);
            if (!changed) continue;
            vc::Tick current = tick;
            // SmartStream sends snapshots, so lastTradedQuantity can omit
            // trades between packets. Prefer the increase in cumulative day
            // volume when available; use last-traded quantity for the first
            // snapshot, a session reset, or feeds without cumulative volume.
            if (pkt.hasVolumeTraded && sub->lastVolume >= 0 &&
                pkt.volumeTradedToday >= sub->lastVolume) {
                current.quantity = static_cast<double>(pkt.volumeTradedToday - sub->lastVolume);
            }
            sub->hasLastSequence = true;
            sub->lastSequence = pkt.sequenceNumber;
            sub->lastPrice = pkt.lastTradedPrice;
            sub->lastVolume = pkt.volumeTradedToday;
            sub->lastQuantity = pkt.lastTradedQuantity;
            sub->lastTimestampMs = info && info->isOption ? optionTradeTimestampMs : pkt.exchangeTimestampMs;
            emitTick(sub, current);
            if (info && info->isOption) {
                optionTradeChanged = true;
                optionTradeQuantity = current.quantity;
            }
        }
        if (optionTradeChanged && info && info->isOption && optionTradeQuantity > 0.0) {
            const double multiplier = info->instrument.contractMultiplier > 0.0
                ? info->instrument.contractMultiplier : 1.0;
            vc::OptionFlowTrade trade;
            trade.timestamp = tick.timestamp;
            trade.right = info->right;
            trade.price = tick.price;
            // SmartStream quantity is in the contract's underlying units.
            trade.quantity = optionTradeQuantity / multiplier;
            trade.multiplier = multiplier;
            if (pkt.hasBestFive && pkt.bestBidCount > 0) trade.bid = pkt.bestBids[0].price;
            if (pkt.hasBestFive && pkt.bestAskCount > 0) trade.ask = pkt.bestAsks[0].price;
            trade.underlying = info->underlying;
            trade.underlyingKey = !optionUnderlyingKey.empty() ? optionUnderlyingKey : info->underlyingKey;
            trade.contractId = info->instrument.cacheKey();
            publishOptionTrade(trade);
        }
    }

    // ---- Market depth (mode 3 best-five) --------------------------------
    if (pkt.subscriptionMode == angelone::kSubscriptionModeSnapQuote && pkt.hasBestFive &&
        (pkt.bestBidCount + pkt.bestAskCount) > 0) {
        angelone::bestFiveToDepth(pkt, m_depthScratch);
        m_depthBook.replace(m_depthScratch);
        publishDepth(m_depthBook.levels());
    }

}

void AngelOneAdapter::emitTick(const std::shared_ptr<Subscription>& sub, const vc::Tick& tick) {
    if (m_shutdown.load(std::memory_order_relaxed) ||
        !m_acceptingCallbacks.load(std::memory_order_relaxed)) return;
    if (!sub || !sub->active.load(std::memory_order_relaxed)) return;
    // The callback is immutable after subscribe; invoke it in place to avoid a
    // std::function copy (and potential allocation) on the hot path.
    if (!sub->callback) return;
    sub->callback(sub->generation, tick);
}

void AngelOneAdapter::publishDepth(std::span<const vc::MarketDepthLevel> levels) {
    if (m_shutdown.load(std::memory_order_relaxed) ||
        !m_acceptingCallbacks.load(std::memory_order_relaxed)) return;
    publishMarketDepth(levels);
}

// ---------------------------------------------------------------------------
// Option Greeks (REST)
// ---------------------------------------------------------------------------

void AngelOneAdapter::requestOptionGreeks(const std::string& underlyingName,
                                          const std::string& expiryDateAngelOne,
                                          std::string underlyingKey) {
    if (m_shutdown.load()) return;
    if (underlyingKey.empty()) underlyingKey = underlyingName;
    const std::string apiUnderlying = optionUnderlyingSymbol(underlyingName);
    auto task = [this, apiUnderlying, expiryDateAngelOne, underlyingKey]() mutable {
        if (m_shutdown.load()) return;
        if (!m_optionGreekLimiter.acquire([this] { return m_restStop || m_shutdown.load(); })) return;
        std::string dataJson;
        std::string failure;
        if (!m_rest.optionGreek(apiUnderlying, expiryDateAngelOne, dataJson,
                [this] { return m_shutdown.load(); }, &failure)) {
            vc::log::info("Option Greeks response failed: underlying=%s expiry=%s reason=%s",
                          apiUnderlying.c_str(), expiryDateAngelOne.c_str(),
                          failure.empty() ? "unknown" : failure.c_str());
            return;
        }
        const std::optional<std::int64_t> expiryNs = angelone::parseExpiryNs(expiryDateAngelOne);
        nlohmann::json data;
        try { data = nlohmann::json::parse(dataJson); } catch (...) {
            vc::log::info("Option Greeks response invalid JSON: underlying=%s expiry=%s", apiUnderlying.c_str(), expiryDateAngelOne.c_str());
            return;
        }
        if (!data.is_array()) {
            vc::log::info("Option Greeks response has no rows: underlying=%s expiry=%s", apiUnderlying.c_str(), expiryDateAngelOne.c_str());
            return;
        }
        vc::log::info("Option Greeks response received: underlying=%s expiry=%s rows=%zu", apiUnderlying.c_str(), expiryDateAngelOne.c_str(), data.size());
        for (const auto& row : data) {
            if (!row.is_object()) continue;
            double strike = 0.0;
            if (auto s = jsonOptDouble(row, "strikePrice")) strike = *s;
            const std::string optionType = row.value("optionType", std::string());
            const vc::OptionRight right = (optionType == "PE") ? vc::OptionRight::Put : vc::OptionRight::Call;
            const std::int64_t expiry = expiryNs.value_or(0);
            const std::string name = row.value("name", apiUnderlying);

            vc::OptionContractKey contract;
            contract.underlying = !underlyingKey.empty() ? underlyingKey : name;
            contract.expiry = expiry;
            contract.strikePrice = strike;
            contract.right = right;

            const std::int64_t tsNs = nowNs();

            vc::OptionQuoteUpdate quote;
            quote.contract = contract;
            quote.timestamp = tsNs;
            quote.delta = jsonOptDouble(row, "delta");
            quote.gamma = jsonOptDouble(row, "gamma");
            quote.theta = jsonOptDouble(row, "theta");
            quote.vega = jsonOptDouble(row, "vega");
            quote.impliedVolatility = jsonOptDouble(row, "impliedVolatility");
            if (m_shutdown.load()) return;
            publishOptionQuote(quote);

            vc::OptionGreeks greeks;
            greeks.timestamp = tsNs;
            greeks.delta = quote.delta; greeks.gamma = quote.gamma; greeks.theta = quote.theta;
            greeks.vega = quote.vega; greeks.rho = quote.rho;
            if (m_shutdown.load()) return;
            publishOptionGreeks(greeks);
        }
    };
    { std::lock_guard lock(m_restMutex); if (m_restStop) return; m_restQueue.push_back(std::move(task)); }
    m_restCv.notify_one();
}

// ---------------------------------------------------------------------------
// async REST worker
// ---------------------------------------------------------------------------

void AngelOneAdapter::restWorker() {
    for (;;) {
        std::function<void()> task;
        {
            std::unique_lock lock(m_restMutex);
            m_restCv.wait(lock, [&] { return m_restStop || !m_restQueue.empty(); });
            if (m_restStop && m_restQueue.empty()) return;
            if (m_restQueue.empty()) continue;
            task = std::move(m_restQueue.front());
            m_restQueue.pop_front();
        }
        if (m_shutdown.load()) return;
        try { task(); } catch (...) {}
    }
}

} // namespace vc::brokers
