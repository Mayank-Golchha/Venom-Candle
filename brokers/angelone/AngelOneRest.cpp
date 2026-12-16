#include "AngelOneRest.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <mutex>
#include <string>
#include <utility>

#include "AngelOneProtocol.h"
#include "brokers/common/JsonHelpers.h"
#include "brokers/common/Totp.h"
#include "nlohmann/json.hpp"

namespace vc::brokers::angelone {

namespace {

bool smartData(const std::string& body, nlohmann::json& outData, std::string& outError) {
    try {
        auto document = nlohmann::json::parse(body);
        bool status = false;
        if (document.contains("status")) {
            const auto& value = document["status"];
            if (value.is_boolean()) status = value.get<bool>();
            else if (value.is_string()) {
                const std::string text = value.get<std::string>();
                status = (text == "true" || text == "1" || text == "SUCCESS");
            } else if (value.is_number()) {
                status = (value.get<int>() != 0);
            }
        }
        if (!status) {
            outError = document.value("message", std::string("SmartAPI error"));
            if (document.contains("errorcode"))
                outError += " [" + document.value("errorcode", std::string()) + "]";
            return false;
        }
        outData = document.contains("data") ? document["data"] : nlohmann::json();
        return true;
    } catch (const std::exception& ex) {
        outError = std::string("invalid JSON: ") + ex.what();
        return false;
    }
}

std::string diagnosticBody(std::string_view body) {
    constexpr std::size_t maxLength = 512;
    std::string line;
    line.reserve(std::min(body.size(), maxLength));
    for (const unsigned char ch : body) {
        if (line.size() >= maxLength) break;
        line.push_back((ch >= 0x20 && ch != 0x7f) ? static_cast<char>(ch) : ' ');
    }
    if (body.size() > maxLength) line += "...";
    return line;
}

bool iequalsLocal(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) return false;
    return true;
}

} // namespace

AngelOneRest::AngelOneRest(Endpoints endpoints) : m_endpoints(std::move(endpoints)) {
    common::RestClient::Options options;
    options.baseUrl = m_endpoints.restBaseUrl;
    options.timeoutSeconds = timeoutSeconds;
    options.userAgent = "VenomCandle/1.0";
    m_http.setOptions(std::move(options));
}

AngelOneRest::~AngelOneRest() {
    std::lock_guard lock(m_mutex);
    common::wipeSecret(m_credentials.jwtToken);
    common::wipeSecret(m_credentials.refreshToken);
    common::wipeSecret(m_credentials.feedToken);
}

void AngelOneRest::setCredentials(Credentials credentials) {
    std::lock_guard lock(m_mutex);
    m_credentials = std::move(credentials);
}

AngelOneRest::Credentials AngelOneRest::credentials() const {
    std::lock_guard lock(m_mutex);
    return m_credentials;
}

void AngelOneRest::setEndpoints(Endpoints endpoints) {
    std::lock_guard lock(m_mutex);
    m_endpoints = std::move(endpoints);
    m_http.setBaseUrl(m_endpoints.restBaseUrl);
    m_http.setTimeoutSeconds(timeoutSeconds);
}

AngelOneRest::Endpoints AngelOneRest::endpoints() const {
    std::lock_guard lock(m_mutex);
    return m_endpoints;
}

common::RestClient::Request AngelOneRest::makeRequest(
    common::RestClient::Method method,
    std::string_view pathOrUrl,
    std::string_view body,
    bool authenticated,
    long timeoutOverrideSeconds) const {
    common::RestClient::Request request;
    request.method = method;
    request.pathOrUrl = std::string(pathOrUrl);
    request.body = std::string(body);
    request.timeoutSeconds = timeoutOverrideSeconds > 0 ? timeoutOverrideSeconds : timeoutSeconds;
    request.followRedirects = true;

    Credentials creds;
    { std::lock_guard lock(m_mutex); creds = m_credentials; }

    request.headers = {
        {"Content-Type", "application/json"},
        {"Accept", "application/json"},
        {"X-UserType", "USER"},
        {"X-SourceID", "WEB"},
        {"X-ClientLocalIP", clientLocalIp},
        {"X-ClientPublicIP", clientPublicIp},
        {"X-MACAddress", macAddress},
    };
    if (!creds.apiKey.empty()) request.headers.push_back({"X-PrivateKey", creds.apiKey});
    if (authenticated && !creds.jwtToken.empty())
        request.headers.push_back({"Authorization", "Bearer " + creds.jwtToken});
    return request;
}

AngelOneRest::Response AngelOneRest::execute(common::RestClient::Method method,
                                             std::string_view pathOrUrl,
                                             std::string_view body,
                                             CancelPredicate cancelled,
                                             bool authenticated,
                                             long timeoutOverrideSeconds) const {
    const auto request = makeRequest(method, pathOrUrl, body, authenticated, timeoutOverrideSeconds);
    const auto http = m_http.execute(request, std::move(cancelled));
    Response response;
    response.status = http.status;
    response.body = http.body;
    response.error = http.error;
    response.cancelled = http.cancelled;
    response.headers.reserve(http.headers.size());
    for (const auto& header : http.headers)
        response.headers.emplace_back(header.name, header.value);
    return response;
}

AngelOneRest::Response AngelOneRest::get(std::string_view pathOrUrl,
                                         CancelPredicate cancelled,
                                         bool authenticated,
                                         long timeoutOverrideSeconds) const {
    return execute(common::RestClient::Method::Get, pathOrUrl, {}, std::move(cancelled),
                   authenticated, timeoutOverrideSeconds);
}

AngelOneRest::Response AngelOneRest::postJson(std::string_view path,
                                              std::string_view jsonBody,
                                              CancelPredicate cancelled,
                                              bool authenticated) const {
    return execute(common::RestClient::Method::Post, path, jsonBody, std::move(cancelled),
                   authenticated);
}

// ---------------------------------------------------------------------------
// SmartAPI operations
// ---------------------------------------------------------------------------

bool AngelOneRest::loginWithPassword(const std::string& clientCode,
                                     const std::string& password,
                                     const std::string& totp,
                                     CancelPredicate cancelled,
                                     std::string* outError) {
    if (outError) outError->clear();
    const auto fail = [outError](std::string message) {
        if (outError) *outError = std::move(message);
        return false;
    };
    nlohmann::json body = {
        {"clientcode", clientCode},
        {"password", password},
        {"totp", totp},
    };
    Response response = postJson("/rest/auth/angelbroking/user/v1/loginByPassword",
                                 body.dump(), std::move(cancelled), /*authenticated=*/false);
    if (!response.error.empty()) return fail(response.error);
    if (response.status < 200 || response.status >= 300) {
        std::string message = "HTTP " + std::to_string(response.status);
        try {
            const auto parsed = nlohmann::json::parse(response.body);
            const auto providerMessage = parsed.value("message", std::string());
            const auto errorCode = parsed.value("errorcode", std::string());
            if (!providerMessage.empty()) message += ": " + providerMessage;
            if (!errorCode.empty()) message += " [" + errorCode + "]";
        } catch (...) {}
        return fail(std::move(message));
    }
    nlohmann::json data;
    std::string error;
    if (!smartData(response.body, data, error)) return fail(std::move(error));
    Credentials creds = credentials();
    creds.clientCode = clientCode;
    creds.jwtToken = common::text(data, "jwtToken", creds.jwtToken);
    creds.refreshToken = common::text(data, "refreshToken", creds.refreshToken);
    creds.feedToken = common::text(data, "feedToken", creds.feedToken);
    setCredentials(std::move(creds));
    if (credentials().jwtToken.empty()) return fail("login response did not contain a JWT token");
    return true;
}

bool AngelOneRest::renewToken(CancelPredicate cancelled) {
    Credentials creds = credentials();
    nlohmann::json body = {{"refreshToken", creds.refreshToken}};
    Response response = postJson("/rest/auth/angelbroking/jwt/v1/generateTokens",
                                 body.dump(), std::move(cancelled), /*authenticated=*/true);
    if (!response.error.empty() || response.status < 200 || response.status >= 300) return false;
    nlohmann::json data;
    std::string error;
    if (!smartData(response.body, data, error)) return false;
    creds = credentials();
    creds.jwtToken = common::text(data, "jwtToken", creds.jwtToken);
    creds.feedToken = common::text(data, "feedToken", creds.feedToken);
    setCredentials(std::move(creds));
    return !credentials().jwtToken.empty();
}

bool AngelOneRest::searchScrip(const std::string& exchange,
                               const std::string& searchscrip,
                               std::string& outExchange,
                               std::string& outTradingSymbol,
                               std::string& outToken,
                               CancelPredicate cancelled,
                               std::string* outError) const {
    if (outError) outError->clear();
    const auto setFailure = [&](std::string message) {
        if (outError) *outError = std::move(message);
        return false;
    };
    nlohmann::json body = {{"exchange", canonicalExchange(exchange)}, {"searchscrip", searchscrip}};
    Response response = postJson("/rest/secure/angelbroking/order/v1/searchScrip",
                                 body.dump(), std::move(cancelled), true);
    if (!response.error.empty()) return setFailure(response.error);
    if (response.status < 200 || response.status >= 300) {
        std::string message = "HTTP " + std::to_string(response.status);
        try {
            const auto parsed = nlohmann::json::parse(response.body);
            const std::string providerMessage = parsed.value("message", std::string());
            const std::string errorCode = parsed.value("errorcode", std::string());
            if (!providerMessage.empty()) message += ": " + providerMessage;
            if (!errorCode.empty()) message += " [" + errorCode + "]";
        } catch (...) {}
        const std::string bodyText = diagnosticBody(response.body);
        if (!bodyText.empty()) message += " response body: " + bodyText;
        return setFailure(std::move(message));
    }
    nlohmann::json data;
    std::string error;
    if (!smartData(response.body, data, error)) return setFailure(error);
    if (!data.is_array()) return setFailure("provider response data is not an array");
    if (data.empty()) return setFailure("no matching instrument returned");
    const nlohmann::json* pick = &data.front();
    for (const auto& item : data) {
        if (iequalsLocal(common::text(item, "tradingsymbol"), searchscrip)) {
            pick = &item;
            break;
        }
    }
    outExchange = common::text(*pick, "exchange", canonicalExchange(exchange));
    outTradingSymbol = common::text(*pick, "tradingsymbol", searchscrip);
    outToken = common::text(*pick, "symboltoken");
    return !outToken.empty() || setFailure("response did not include a symbol token");
}

bool AngelOneRest::getCandleData(const std::string& exchange,
                                 const std::string& symbolToken,
                                 const std::string& interval,
                                 const std::string& fromIst,
                                 const std::string& toIst,
                                 std::vector<vc::Candle>& outCandles,
                                 CancelPredicate cancelled,
                                 std::string* outError) const {
    if (outError) outError->clear();
    nlohmann::json body = {
        {"exchange", canonicalExchange(exchange)},
        {"symboltoken", symbolToken},
        {"interval", interval},
        {"fromdate", fromIst},
        {"todate", toIst},
    };
    Response response = postJson("/rest/secure/angelbroking/historical/v1/getCandleData",
                                 body.dump(), std::move(cancelled), true);
    const auto setFailure = [&](std::string message) {
        if (outError) *outError = std::move(message);
        return false;
    };
    if (!response.error.empty()) return setFailure(response.error);
    if (response.status < 200 || response.status >= 300) {
        std::string message = "HTTP " + std::to_string(response.status);
        try {
            const auto parsed = nlohmann::json::parse(response.body);
            const std::string providerMessage = parsed.value("message", std::string());
            const std::string errorCode = parsed.value("errorcode", std::string());
            if (!providerMessage.empty()) message += ": " + providerMessage;
            if (!errorCode.empty()) message += " [" + errorCode + "]";
        } catch (...) {}
        const std::string bodyText = diagnosticBody(response.body);
        if (!bodyText.empty()) message += " response body: " + bodyText;
        return setFailure(std::move(message));
    }
    nlohmann::json data;
    std::string error;
    if (!smartData(response.body, data, error)) return setFailure(error);
    if (!data.is_array()) return setFailure("provider response data is not an array");
    for (const auto& row : data) {
        if (!row.is_array() || row.size() < 6) continue;
        vc::Candle candle;
        if (row[0].is_string()) {
            const std::string timestamp = row[0].get<std::string>();
            auto ns = parseTimestampNs(timestamp, kIstOffsetMinutes); // Angel One uses +05:30
            if (!ns) continue;
            candle.openTime = *ns;
        } else if (row[0].is_number()) {
            candle.openTime = msToNs(row[0].get<std::int64_t>()); // tolerate epoch-ms
        } else {
            continue;
        }
        // Candle rows are arrays, not objects, so read the positional column
        // directly. Provider numeric fields occasionally arrive as strings.
        const auto numberAt = [&row](std::size_t index) -> double {
            if (!row.is_array() || index >= row.size()) return 0.0;
            const auto& value = row[index];
            if (value.is_number()) return value.get<double>();
            if (value.is_string()) {
                try { return std::stod(value.get<std::string>()); } catch (...) {}
            }
            return 0.0;
        };
        candle.open = numberAt(1);
        candle.high = numberAt(2);
        candle.low = numberAt(3);
        candle.close = numberAt(4);
        candle.volume = numberAt(5);
        outCandles.push_back(candle);
    }
    return true;
}

AngelOneRest::Response AngelOneRest::getScripMaster(CancelPredicate cancelled,
                                                     long timeoutOverrideSeconds) const {
    std::string url;
    { std::lock_guard lock(m_mutex); url = m_endpoints.scripMasterUrl; }
    return get(url, std::move(cancelled), /*authenticated=*/false, timeoutOverrideSeconds);
}

bool AngelOneRest::optionGreek(const std::string& underlyingName,
                               const std::string& expiryDateAngelOne,
                               std::string& outDataJson,
                               CancelPredicate cancelled,
                               std::string* outError) const {
    if (outError) outError->clear();
    const auto fail = [outError](std::string message) {
        if (outError) *outError = std::move(message);
        return false;
    };
    nlohmann::json body = {{"name", underlyingName}, {"expirydate", expiryDateAngelOne}};
    Response response = postJson("/rest/secure/angelbroking/marketData/v1/optionGreek",
                                 body.dump(), std::move(cancelled), true);
    if (response.cancelled) return fail("request cancelled");
    if (!response.error.empty()) return fail("transport error: " + response.error);
    if (response.status < 200 || response.status >= 300) {
        std::string message = "HTTP " + std::to_string(response.status);
        try {
            const auto parsed = nlohmann::json::parse(response.body);
            const auto providerMessage = parsed.value("message", std::string());
            const auto errorCode = parsed.value("errorcode", std::string());
            if (!providerMessage.empty()) message += ": " + providerMessage;
            if (!errorCode.empty()) message += " [" + errorCode + "]";
        } catch (...) {}
        return fail(std::move(message));
    }
    nlohmann::json data;
    std::string error;
    if (!smartData(response.body, data, error)) return fail(std::move(error));
    outDataJson = data.dump();
    return true;
}

AngelOneRest::Response AngelOneRest::marketQuote(
        std::string_view mode,
        const std::vector<std::pair<std::string, std::vector<std::string>>>& exchangeTokens,
        CancelPredicate cancelled) const {
    nlohmann::json tokens = nlohmann::json::object();
    for (const auto& [exchange, list] : exchangeTokens) tokens[canonicalExchange(exchange)] = list;
    nlohmann::json body = {{"mode", std::string(mode)}, {"exchangeTokens", tokens}};
    return postJson("/rest/secure/angelbroking/market/v1/quote", body.dump(), std::move(cancelled), true);
}

} // namespace vc::brokers::angelone
