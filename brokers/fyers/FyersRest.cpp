#include "FyersRest.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include <utility>

#include <openssl/evp.h>

#include "brokers/common/JsonHelpers.h"
#include "brokers/common/Totp.h"
#include "nlohmann/json.hpp"

namespace vc::brokers::fyers {

namespace {

constexpr const char* kHexDigits = "0123456789abcdef";

std::string sha256Hex(std::string_view input) {
    unsigned char digest[EVP_MAX_MD_SIZE]{};
    unsigned int length = 0;
    EVP_MD_CTX* context = EVP_MD_CTX_new();
    if (context == nullptr) return {};
    const bool ok = EVP_DigestInit_ex(context, EVP_sha256(), nullptr) == 1 &&
                    EVP_DigestUpdate(context, input.data(), input.size()) == 1 &&
                    EVP_DigestFinal_ex(context, digest, &length) == 1;
    EVP_MD_CTX_free(context);
    if (!ok) return {};
    std::string out;
    out.reserve(length * 2);
    for (unsigned int i = 0; i < length; ++i) {
        out.push_back(kHexDigits[(digest[i] >> 4u) & 0x0fu]);
        out.push_back(kHexDigits[digest[i] & 0x0fu]);
    }
    return out;
}

std::string urlEncode(std::string_view text) {
    std::string out;
    out.reserve(text.size() * 3);
    for (const unsigned char ch : text) {
        const bool unreserved = std::isalnum(ch) || ch == '-' || ch == '_' ||
                                ch == '.' || ch == '~';
        if (unreserved) {
            out.push_back(static_cast<char>(ch));
        } else {
            out.push_back('%');
            out.push_back(kHexDigits[(ch >> 4u) & 0x0fu]);
            out.push_back(kHexDigits[ch & 0x0fu]);
        }
    }
    return out;
}

std::string diagnosticBody(std::string_view body) {
    constexpr std::size_t maxLength = 256;
    std::string out;
    out.reserve(std::min(body.size(), maxLength));
    for (const unsigned char ch : body) {
        if (out.size() >= maxLength) break;
        out.push_back((ch >= 0x20 && ch != 0x7f) ? static_cast<char>(ch) : ' ');
    }
    if (body.size() > maxLength) out += "...";
    return out;
}

std::string providerError(const nlohmann::json& document) {
    std::string message = "Fyers API error";
    if (document.is_object()) {
        const std::string providerMessage = common::text(document, "message");
        if (!providerMessage.empty()) message = providerMessage;
        else if (const std::string text = common::text(document, "error"); !text.empty())
            message = text;
        if (const auto code = common::optionalInteger(document, "code"))
            message += " [" + std::to_string(*code) + "]";
    }
    return message;
}

bool fyersData(std::string_view body, nlohmann::json& data, std::string& error,
               bool allowNoData) {
    error.clear();
    try {
        const auto document = nlohmann::json::parse(body.begin(), body.end());
        if (!document.is_object()) {
            error = "Fyers returned a non-object response";
            return false;
        }
        const std::string status = common::text(document, "s");
        if (status == "ok") {
            data = document.contains("data") ? document["data"] : nlohmann::json();
            return true;
        }
        if (status == "no_data" && allowNoData) {
            data = nlohmann::json();
            return true;
        }
        error = providerError(document);
        const std::string diagnostic = diagnosticBody(body);
        if (!diagnostic.empty()) error += " response: " + diagnostic;
        return false;
    } catch (const std::exception& exception) {
        error = std::string("invalid JSON from Fyers: ") + exception.what();
        return false;
    }
}

double numberAt(const nlohmann::json& row, std::size_t index) {
    if (!row.is_array() || index >= row.size()) return 0.0;
    const auto& value = row[index];
    if (value.is_number()) return value.get<double>();
    if (value.is_string()) {
        try { return std::stod(value.get<std::string>()); } catch (...) {}
    }
    return 0.0;
}

std::int64_t integerAt(const nlohmann::json& row, std::size_t index,
                       std::int64_t fallback = 0) {
    if (!row.is_array() || index >= row.size()) return fallback;
    const auto& value = row[index];
    if (value.is_number_integer()) return value.get<std::int64_t>();
    if (value.is_number_unsigned())
        return static_cast<std::int64_t>(value.get<std::uint64_t>());
    if (value.is_number_float()) return static_cast<std::int64_t>(value.get<double>());
    if (value.is_string()) {
        try { return std::stoll(value.get<std::string>()); } catch (...) {}
    }
    return fallback;
}

std::string normalizeAccessToken(std::string_view clientId,
                                 std::string_view token) {
    if (token.empty()) return {};
    if (token.find(':') != std::string_view::npos) return std::string(token);
    std::string out;
    out.reserve(clientId.size() + 1 + token.size());
    out.append(clientId.data(), clientId.size());
    out.push_back(':');
    out.append(token.data(), token.size());
    return out;
}

} // namespace

FyersRest::FyersRest(Endpoints endpoints) : m_endpoints(std::move(endpoints)) {
    common::RestClient::Options options;
    options.timeoutSeconds = timeoutSeconds;
    options.userAgent = "VenomCandle/1.0";
    m_http.setOptions(std::move(options));
}

FyersRest::~FyersRest() {
    std::lock_guard lock(m_mutex);
    common::wipeSecret(m_credentials.accessToken);
    common::wipeSecret(m_credentials.refreshToken);
    common::wipeSecret(m_credentials.secretKey);
}

void FyersRest::setCredentials(Credentials credentials) {
    std::lock_guard lock(m_mutex);
    m_credentials = std::move(credentials);
}

FyersRest::Credentials FyersRest::credentials() const {
    std::lock_guard lock(m_mutex);
    return m_credentials;
}

void FyersRest::setEndpoints(Endpoints endpoints) {
    std::lock_guard lock(m_mutex);
    m_endpoints = std::move(endpoints);
}

FyersRest::Endpoints FyersRest::endpoints() const {
    std::lock_guard lock(m_mutex);
    return m_endpoints;
}

std::string FyersRest::authorizationHeader() const {
    std::lock_guard lock(m_mutex);
    if (m_credentials.accessToken.empty()) return {};
    if (m_credentials.accessToken.find(':') != std::string::npos)
        return m_credentials.accessToken;
    return m_credentials.clientId + ":" + m_credentials.accessToken;
}

std::string FyersRest::appIdHash() const {
    Credentials credentials;
    { std::lock_guard lock(m_mutex); credentials = m_credentials; }
    if (credentials.clientId.empty() || credentials.secretKey.empty()) return {};
    return sha256Hex(credentials.clientId + ":" + credentials.secretKey);
}

FyersRest::Response FyersRest::execute(std::string_view absoluteUrl,
                                       common::RestClient::Method method,
                                       std::string_view body,
                                       CancelPredicate cancelled,
                                       bool authenticated,
                                       long timeoutOverrideSeconds) const {
    common::RestClient::Request request;
    request.method = method;
    request.pathOrUrl = std::string(absoluteUrl);
    request.body = std::string(body);
    request.timeoutSeconds = timeoutOverrideSeconds > 0 ? timeoutOverrideSeconds : timeoutSeconds;
    request.followRedirects = true;
    request.headers = {
        {"Content-Type", "application/json"},
        {"Accept", "application/json"},
    };
    if (authenticated) {
        const std::string authorization = authorizationHeader();
        if (!authorization.empty()) request.headers.push_back({"Authorization", authorization});
    }
    return m_http.execute(request, std::move(cancelled));
}

bool FyersRest::exchangeAuthCode(std::string_view authCode,
                                 CancelPredicate cancelled,
                                 std::string* outError) {
    if (outError) outError->clear();
    const auto fail = [outError](std::string message) {
        if (outError) *outError = std::move(message);
        return false;
    };
    if (authCode.empty()) return fail("authorization code is empty");
    const std::string hash = appIdHash();
    if (hash.empty()) return fail("client id and secret key are required to exchange an auth code");
    Endpoints endpoints;
    Credentials credentials;
    {
        std::lock_guard lock(m_mutex);
        endpoints = m_endpoints;
        credentials = m_credentials;
    }
    nlohmann::json body = {
        {"grant_type", "authorization_code"},
        {"appIdHash", hash},
        {"code", std::string(authCode)},
    };
    const Response response = execute(endpoints.apiBaseUrl + "/validate-authcode",
                                      common::RestClient::Method::Post, body.dump(),
                                      std::move(cancelled), /*authenticated=*/false);
    if (!response.error.empty()) return fail(response.error);
    if (response.status < 200 || response.status >= 300) {
        std::string message = "Fyers token exchange failed: HTTP " + std::to_string(response.status);
        const std::string diagnostic = diagnosticBody(response.body);
        if (!diagnostic.empty()) message += " response: " + diagnostic;
        return fail(std::move(message));
    }
    try {
        const auto document = nlohmann::json::parse(response.body);
        if (common::text(document, "s") != "ok") return fail(providerError(document));
        credentials.accessToken = normalizeAccessToken(
            credentials.clientId, common::text(document, "access_token"));
        const std::string refresh = common::text(document, "refresh_token");
        if (!refresh.empty()) credentials.refreshToken = refresh;
        if (credentials.accessToken.empty())
            return fail("Fyers token response did not contain an access token");
        setCredentials(std::move(credentials));
        return true;
    } catch (const std::exception& exception) {
        return fail(std::string("invalid Fyers token response: ") + exception.what());
    }
}

bool FyersRest::refreshAccessToken(CancelPredicate cancelled, std::string* outError) {
    if (outError) outError->clear();
    const auto fail = [outError](std::string message) {
        if (outError) *outError = std::move(message);
        return false;
    };
    Credentials credentials;
    Endpoints endpoints;
    {
        std::lock_guard lock(m_mutex);
        credentials = m_credentials;
        endpoints = m_endpoints;
    }
    if (credentials.refreshToken.empty()) return fail("no Fyers refresh token is configured");
    const std::string hash = appIdHash();
    if (hash.empty()) return fail("client id and secret key are required to refresh a token");
    nlohmann::json body = {
        {"grant_type", "refresh_token"},
        {"appIdHash", hash},
        {"refresh_token", credentials.refreshToken},
    };
    const Response response = execute(endpoints.apiBaseUrl + "/token",
                                      common::RestClient::Method::Post, body.dump(),
                                      std::move(cancelled), /*authenticated=*/false);
    if (!response.error.empty()) return fail(response.error);
    if (response.status < 200 || response.status >= 300)
        return fail("Fyers token refresh failed: HTTP " + std::to_string(response.status));
    try {
        const auto document = nlohmann::json::parse(response.body);
        if (common::text(document, "s") != "ok") return fail(providerError(document));
        credentials.accessToken = normalizeAccessToken(
            credentials.clientId, common::text(document, "access_token"));
        const std::string refresh = common::text(document, "refresh_token");
        if (!refresh.empty()) credentials.refreshToken = refresh;
        if (credentials.accessToken.empty())
            return fail("Fyers refresh response did not contain an access token");
        setCredentials(std::move(credentials));
        return true;
    } catch (const std::exception& exception) {
        return fail(std::string("invalid Fyers refresh response: ") + exception.what());
    }
}

std::string FyersRest::resolveTbtSocketUrl(CancelPredicate cancelled,
                                           std::string* outError) const {
    if (outError) outError->clear();
    Endpoints endpoints;
    { std::lock_guard lock(m_mutex); endpoints = m_endpoints; }
    const Response response = execute(endpoints.tbtUrl, common::RestClient::Method::Get, {},
                                      std::move(cancelled), /*authenticated=*/true);
    if (!response.error.empty() || response.status < 200 || response.status >= 300) {
        if (outError) {
            *outError = response.error.empty()
                ? "Fyers TBT bootstrap failed: HTTP " + std::to_string(response.status)
                : response.error;
        }
        return {};
    }
    try {
        const auto document = nlohmann::json::parse(response.body);
        if (document.contains("data") && document["data"].is_object()) {
            const std::string url = common::text(document["data"], "socket_url");
            if (!url.empty()) return url;
        }
        if (outError) *outError = "Fyers TBT bootstrap response did not contain data.socket_url";
    } catch (const std::exception& exception) {
        if (outError) *outError = std::string("invalid Fyers TBT bootstrap response: ") + exception.what();
    }
    return {};
}

bool FyersRest::history(std::string_view symbol, std::string_view resolution,
                        std::int64_t fromSeconds, std::int64_t toSeconds,
                        bool continuous, bool openInterest,
                        std::vector<vc::Candle>& outCandles,
                        CancelPredicate cancelled, std::string* outError) const {
    if (outError) outError->clear();
    const auto fail = [outError](std::string message) {
        if (outError) *outError = std::move(message);
        return false;
    };
    Endpoints endpoints;
    { std::lock_guard lock(m_mutex); endpoints = m_endpoints; }
    std::string url = endpoints.dataBaseUrl;
    url += "/history?symbol=";
    url += urlEncode(symbol);
    url += "&resolution=";
    url += urlEncode(resolution);
    url += "&date_format=0&range_from=";
    url += std::to_string(fromSeconds);
    url += "&range_to=";
    url += std::to_string(toSeconds);
    url += continuous ? "&cont_flag=1" : "&cont_flag=0";
    if (openInterest) url += "&oi_flag=1";

    const Response response = execute(url, common::RestClient::Method::Get, {},
                                      std::move(cancelled), /*authenticated=*/true);
    if (!response.error.empty()) return fail(response.error);
    if (response.status < 200 || response.status >= 300) {
        std::string message = "Fyers history request failed: HTTP " +
                              std::to_string(response.status);
        const std::string diagnostic = diagnosticBody(response.body);
        if (!diagnostic.empty()) message += " response: " + diagnostic;
        return fail(std::move(message));
    }
    try {
        const auto document = nlohmann::json::parse(response.body);
        if (!document.is_object()) return fail("Fyers history response was not an object");
        const std::string status = common::text(document, "s");
        if (status == "no_data") return true;
        if (status != "ok") return fail(providerError(document));
        const nlohmann::json* candles = nullptr;
        if (document.contains("candles")) candles = &document["candles"];
        else if (document.contains("data") && document["data"].is_object() &&
                 document["data"].contains("candles"))
            candles = &document["data"]["candles"];
        if (candles == nullptr || candles->is_null()) return true;
        if (!candles->is_array()) return fail("Fyers history candles is not an array");
        for (const auto& row : *candles) {
            if (!row.is_array() || row.size() < 6) continue;
            const std::int64_t stamp = integerAt(row, 0);
            if (stamp <= 0) continue;
            vc::Candle candle;
            // Historical timestamps are documented as epoch seconds; accept
            // milliseconds defensively if the server changes units.
            candle.openTime = stamp > 100'000'000'000ll
                ? stamp * 1'000'000ll : stamp * 1'000'000'000ll;
            candle.open = numberAt(row, 1);
            candle.high = numberAt(row, 2);
            candle.low = numberAt(row, 3);
            candle.close = numberAt(row, 4);
            candle.volume = numberAt(row, 5);
            if (!std::isfinite(candle.open) || !std::isfinite(candle.high) ||
                !std::isfinite(candle.low) || !std::isfinite(candle.close)) continue;
            outCandles.push_back(candle);
        }
        return true;
    } catch (const std::exception& exception) {
        return fail(std::string("invalid Fyers history response: ") + exception.what());
    }
}

bool FyersRest::quotes(std::span<const std::string> symbols,
                       std::vector<RestQuote>& outQuotes,
                       CancelPredicate cancelled, std::string* outError) const {
    if (outError) outError->clear();
    const auto fail = [outError](std::string message) {
        if (outError) *outError = std::move(message);
        return false;
    };
    if (symbols.empty()) return true;
    Endpoints endpoints;
    { std::lock_guard lock(m_mutex); endpoints = m_endpoints; }
    std::string url = endpoints.dataBaseUrl;
    url += "/quotes?symbols=";
    for (std::size_t i = 0; i < symbols.size(); ++i) {
        if (i != 0) url.push_back(',');
        url += urlEncode(symbols[i]);
    }
    const Response response = execute(url, common::RestClient::Method::Get, {},
                                      std::move(cancelled), /*authenticated=*/true);
    if (!response.error.empty()) return fail(response.error);
    if (response.status < 200 || response.status >= 300)
        return fail("Fyers quotes request failed: HTTP " + std::to_string(response.status));
    try {
        const auto document = nlohmann::json::parse(response.body);
        if (!document.is_object()) return fail("Fyers quotes response was not an object");
        if (common::text(document, "s") != "ok") return fail(providerError(document));
        const auto it = document.find("d");
        if (it == document.end() || !it->is_array()) return true;
        for (const auto& row : *it) {
            if (!row.is_object()) continue;
            RestQuote quote;
            quote.symbol = common::text(row, "n");
            if (quote.symbol.empty()) quote.symbol = common::text(row, "symbol");
            const auto values = row.find("v");
            if (values == row.end() || !values->is_object()) continue;
            quote.ltp = common::number(*values, "lp");
            quote.previousClose = common::number(*values, "prev_close_price");
            quote.bid = common::number(*values, "bid");
            quote.ask = common::number(*values, "ask");
            if (const auto volume = common::optionalInteger(*values, "volume"))
                quote.volume = static_cast<std::uint64_t>(std::max<std::int64_t>(0, *volume));
            if (!quote.symbol.empty() && quote.ltp > 0.0 && std::isfinite(quote.ltp))
                outQuotes.push_back(std::move(quote));
        }
        return true;
    } catch (const std::exception& exception) {
        return fail(std::string("invalid Fyers quotes response: ") + exception.what());
    }
}

bool FyersRest::optionChain(std::string_view underlyingTicker, int strikeCount,
                            std::int64_t expirySeconds, bool greeks,
                            std::string& outDataJson,
                            CancelPredicate cancelled, std::string* outError) const {
    if (outError) outError->clear();
    const auto fail = [outError](std::string message) {
        if (outError) *outError = std::move(message);
        return false;
    };
    Endpoints endpoints;
    { std::lock_guard lock(m_mutex); endpoints = m_endpoints; }
    const int count = std::clamp(strikeCount, 1, 50);
    std::string url = endpoints.dataBaseUrl;
    url += "/options-chain-v3?symbol=";
    url += urlEncode(underlyingTicker);
    url += "&strikecount=";
    url += std::to_string(count);
    if (expirySeconds > 0) {
        url += "&timestamp=";
        url += std::to_string(expirySeconds);
    }
    if (greeks) url += "&greeks=1";

    const Response response = execute(url, common::RestClient::Method::Get, {},
                                      std::move(cancelled), /*authenticated=*/true);
    if (!response.error.empty()) return fail(response.error);
    if (response.status < 200 || response.status >= 300)
        return fail("Fyers option-chain request failed: HTTP " + std::to_string(response.status));
    nlohmann::json data;
    std::string error;
    if (!fyersData(response.body, data, error, /*allowNoData=*/false))
        return fail(std::move(error));
    outDataJson = data.dump();
    return true;
}

FyersRest::Response FyersRest::downloadSymbolMaster(std::string_view url,
                                                    CancelPredicate cancelled,
                                                    long timeoutOverrideSeconds) const {
    return execute(url, common::RestClient::Method::Get, {}, std::move(cancelled),
                   /*authenticated=*/false, timeoutOverrideSeconds);
}

} // namespace vc::brokers::fyers
