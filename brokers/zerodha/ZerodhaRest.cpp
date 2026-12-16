#include "ZerodhaRest.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>

#include "brokers/common/JsonHelpers.h"
#include "brokers/common/Totp.h"
#include "nlohmann/json.hpp"

#include "ZerodhaProtocol.h"

namespace vc::brokers::zerodha {

namespace {

std::string upperAscii(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const unsigned char ch : text)
        out.push_back(static_cast<char>(std::toupper(ch)));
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
    std::string message = "Kite Connect API error";
    if (document.is_object()) {
        const std::string providerMessage = common::text(document, "message");
        if (!providerMessage.empty()) message = providerMessage;
        else if (const std::string error = common::text(document, "error"); !error.empty())
            message = error;
        const std::string type = common::text(document, "error_type");
        if (!type.empty()) message += " [" + type + "]";
    }
    return message;
}

std::string responseFailure(std::string_view prefix, const ZerodhaRest::Response& response) {
    std::string message(prefix);
    message += ": HTTP " + std::to_string(response.status);
    if (!response.error.empty()) message = std::string(prefix) + ": " + response.error;
    else if (!response.body.empty()) message += " response: " + diagnosticBody(response.body);
    return message;
}

double arrayNumber(const nlohmann::json& row, std::size_t index) {
    if (!row.is_array() || index >= row.size()) return 0.0;
    const auto& value = row[index];
    if (value.is_number()) return value.get<double>();
    if (value.is_string()) {
        try { return std::stod(value.get<std::string>()); } catch (...) {}
    }
    return 0.0;
}

std::string arrayText(const nlohmann::json& row, std::size_t index) {
    if (!row.is_array() || index >= row.size()) return {};
    const auto& value = row[index];
    if (value.is_string()) return value.get<std::string>();
    return {};
}

std::optional<double> depthPrice(const nlohmann::json& depth, const char* side,
                                 const char* field) {
    if (!depth.is_object()) return std::nullopt;
    const auto list = depth.find(side);
    if (list == depth.end() || !list->is_array() || list->empty()) return std::nullopt;
    const auto& first = (*list)[0];
    if (!first.is_object()) return std::nullopt;
    return common::optionalDouble(first, field);
}

} // namespace

ZerodhaRest::ZerodhaRest(Endpoints endpoints) : m_endpoints(std::move(endpoints)) {
    common::RestClient::Options options;
    options.timeoutSeconds = timeoutSeconds;
    options.userAgent = "VenomCandle/1.0";
    m_http.setOptions(std::move(options));
}

ZerodhaRest::~ZerodhaRest() {
    std::lock_guard lock(m_mutex);
    common::wipeSecret(m_credentials.apiSecret);
    common::wipeSecret(m_credentials.accessToken);
    common::wipeSecret(m_credentials.requestToken);
}

void ZerodhaRest::setCredentials(Credentials credentials) {
    std::lock_guard lock(m_mutex);
    m_credentials = std::move(credentials);
}

ZerodhaRest::Credentials ZerodhaRest::credentials() const {
    std::lock_guard lock(m_mutex);
    return m_credentials;
}

void ZerodhaRest::setEndpoints(Endpoints endpoints) {
    std::lock_guard lock(m_mutex);
    m_endpoints = std::move(endpoints);
}

ZerodhaRest::Endpoints ZerodhaRest::endpoints() const {
    std::lock_guard lock(m_mutex);
    return m_endpoints;
}

std::string ZerodhaRest::loginUrl() const {
    Endpoints endpoints;
    Credentials credentials;
    {
        std::lock_guard lock(m_mutex);
        endpoints = m_endpoints;
        credentials = m_credentials;
    }
    std::string url = endpoints.loginUrl;
    url += url.find('?') == std::string::npos ? "?v=3&api_key=" : "&v=3&api_key=";
    url += urlEncode(credentials.apiKey);
    return url;
}

std::vector<common::RestClient::Header> ZerodhaRest::authHeaders() const {
    std::lock_guard lock(m_mutex);
    std::vector<common::RestClient::Header> headers;
    if (!m_credentials.apiKey.empty() && !m_credentials.accessToken.empty()) {
        headers.push_back({"Authorization", "token " + m_credentials.apiKey + ":" +
                                                m_credentials.accessToken});
    }
    return headers;
}

ZerodhaRest::Response ZerodhaRest::execute(
    std::string_view absoluteUrl, common::RestClient::Method method,
    std::string_view body, CancelPredicate cancelled, bool authenticated,
    long timeoutOverrideSeconds, std::string_view contentType,
    std::vector<common::RestClient::Header> extraHeaders) const {
    common::RestClient::Request request;
    request.method = method;
    request.pathOrUrl = std::string(absoluteUrl);
    request.body = std::string(body);
    request.timeoutSeconds =
        timeoutOverrideSeconds > 0 ? timeoutOverrideSeconds : timeoutSeconds;
    request.followRedirects = true;
    request.headers = {
        {"Accept", "*/*"},
        {"Content-Type", std::string(contentType)},
        {"X-Kite-Version", "3"},
    };
    if (authenticated) {
        auto headers = authHeaders();
        request.headers.insert(request.headers.end(), headers.begin(), headers.end());
    }
    request.headers.insert(request.headers.end(), extraHeaders.begin(),
                           extraHeaders.end());
    return m_http.execute(request, std::move(cancelled));
}

bool ZerodhaRest::exchangeRequestToken(CancelPredicate cancelled, std::string* outError) {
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
    if (credentials.apiKey.empty()) return fail("Kite api_key is required.");
    if (credentials.apiSecret.empty())
        return fail("Kite api_secret is required for token exchange.");
    if (credentials.requestToken.empty())
        return fail("Kite request_token is required for token exchange.");

    const std::string checksum =
        sha256Hex(credentials.apiKey + credentials.requestToken + credentials.apiSecret);
    if (checksum.empty()) return fail("Could not compute the Kite session checksum.");

    std::string body;
    body.reserve(128 + credentials.requestToken.size());
    body += "api_key=";
    body += urlEncode(credentials.apiKey);
    body += "&request_token=";
    body += urlEncode(credentials.requestToken);
    body += "&checksum=";
    body += checksum;

    const Response response = execute(
        endpoints.apiBaseUrl + "/session/token",
        common::RestClient::Method::Post, body, std::move(cancelled),
        /*authenticated=*/false, 0, "application/x-www-form-urlencoded");
    if (!response.ok())
        return fail(responseFailure("Kite token exchange failed", response));
    try {
        const auto document = nlohmann::json::parse(response.body);
        if (!document.is_object()) return fail("Kite token response was not an object.");
        if (common::text(document, "status") == "error") return fail(providerError(document));
        const auto data = document.find("data");
        if (data == document.end() || !data->is_object())
            return fail("Kite token response did not contain data.");
        std::string token = common::text(*data, "access_token");
        if (token.empty()) token = common::text(*data, "accessToken");
        if (token.empty())
            return fail("Kite token response did not contain an access token.");

        const std::string userId = common::text(*data, "user_id");
        {
            std::lock_guard lock(m_mutex);
            common::wipeSecret(m_credentials.accessToken);
            common::wipeSecret(m_credentials.requestToken);
            m_credentials.accessToken = std::move(token);
            m_credentials.requestToken.clear();
            if (!userId.empty()) m_credentials.userId = userId;
        }
        return true;
    } catch (const std::exception& exception) {
        return fail(std::string("invalid Kite token response: ") + exception.what());
    }
}

bool ZerodhaRest::validateProfile(CancelPredicate cancelled, std::string* outError) const {
    if (outError) outError->clear();
    Endpoints endpoints;
    {
        std::lock_guard lock(m_mutex);
        endpoints = m_endpoints;
    }
    const Response response = execute(endpoints.apiBaseUrl + "/user/profile",
                                      common::RestClient::Method::Get, {},
                                      std::move(cancelled), /*authenticated=*/true);
    if (!response.ok()) {
        if (outError) *outError = responseFailure("Kite profile request failed", response);
        return false;
    }
    return true;
}

bool ZerodhaRest::history(const HistoryRequest& request,
                          std::vector<vc::Candle>& outCandles,
                          CancelPredicate cancelled, std::string* outError) const {
    if (outError) outError->clear();
    const auto fail = [outError](std::string message) {
        if (outError) *outError = std::move(message);
        return false;
    };
    if (request.instrumentToken.empty())
        return fail("Kite history requires an instrument token.");
    if (request.intervalName.empty())
        return fail("Kite history requires an interval.");
    if (request.fromDateTime.empty() || request.toDateTime.empty())
        return fail("Kite history requires a date range.");

    Endpoints endpoints;
    {
        std::lock_guard lock(m_mutex);
        endpoints = m_endpoints;
    }

    std::string url = endpoints.apiBaseUrl + "/instruments/historical/";
    url += urlEncode(request.instrumentToken);
    url += "/";
    url += urlEncode(request.intervalName);
    url += "?from=";
    url += urlEncode(request.fromDateTime);
    url += "&to=";
    url += urlEncode(request.toDateTime);
    url += "&continuous=";
    url += request.continuous ? "1" : "0";
    url += "&oi=";
    url += request.openInterest ? "1" : "0";

    const Response response = execute(url, common::RestClient::Method::Get, {},
                                      std::move(cancelled), /*authenticated=*/true);
    if (!response.ok())
        return fail(responseFailure("Kite history request failed", response));
    try {
        const auto document = nlohmann::json::parse(response.body);
        if (!document.is_object()) return fail("Kite history response was not an object.");
        if (common::text(document, "status") == "error") return fail(providerError(document));
        const auto data = document.find("data");
        if (data == document.end() || !data->is_object()) return true;
        const auto candles = data->find("candles");
        if (candles == data->end() || !candles->is_array()) return true;

        outCandles.reserve(outCandles.size() + candles->size());
        for (const auto& row : *candles) {
            if (!row.is_array() || row.size() < 6) continue;
            const std::int64_t openTime = parseIsoTimestamp(arrayText(row, 0));
            if (openTime <= 0) continue;
            vc::Candle candle;
            candle.openTime = openTime;
            candle.open = arrayNumber(row, 1);
            candle.high = arrayNumber(row, 2);
            candle.low = arrayNumber(row, 3);
            candle.close = arrayNumber(row, 4);
            candle.volume = arrayNumber(row, 5);
            if (!std::isfinite(candle.open) || !std::isfinite(candle.high) ||
                !std::isfinite(candle.low) || !std::isfinite(candle.close))
                continue;
            outCandles.push_back(candle);
        }
        return true;
    } catch (const std::exception& exception) {
        return fail(std::string("invalid Kite history response: ") + exception.what());
    }
}

bool ZerodhaRest::quotes(std::span<const QuoteRequest> requests,
                         std::vector<RestQuote>& outQuotes,
                         CancelPredicate cancelled, std::string* outError) const {
    if (outError) outError->clear();
    const auto fail = [outError](std::string message) {
        if (outError) *outError = std::move(message);
        return false;
    };
    if (requests.empty()) return true;

    Endpoints endpoints;
    {
        std::lock_guard lock(m_mutex);
        endpoints = m_endpoints;
    }

    std::unordered_map<std::string, const QuoteRequest*> wanted;
    wanted.reserve(requests.size());
    std::string url = endpoints.apiBaseUrl + "/quote";
    bool first = true;
    for (const auto& request : requests) {
        if (request.exchange.empty() || request.symbol.empty()) continue;
        const std::string key = request.exchange + ":" + request.symbol;
        if (!wanted.emplace(key, &request).second) continue;
        url += first ? "?i=" : "&i=";
        first = false;
        url += urlEncode(key);
    }
    if (wanted.empty()) return true;

    const Response response = execute(url, common::RestClient::Method::Get, {},
                                      std::move(cancelled), /*authenticated=*/true);
    if (!response.ok())
        return fail(responseFailure("Kite quote request failed", response));
    try {
        const auto document = nlohmann::json::parse(response.body);
        if (!document.is_object()) return fail("Kite quote response was not an object.");
        if (common::text(document, "status") == "error") return fail(providerError(document));
        const auto data = document.find("data");
        if (data == document.end() || !data->is_object())
            return fail("Kite quote response did not contain data.");

        for (auto rowIt = data->begin(); rowIt != data->end(); ++rowIt) {
            const auto requestIt = wanted.find(rowIt.key());
            if (requestIt == wanted.end() || !rowIt.value().is_object()) continue;
            const auto& row = rowIt.value();

            RestQuote quote;
            quote.exchange = requestIt->second->exchange;
            quote.symbol = requestIt->second->symbol;
            quote.token = common::text(row, "instrument_token");
            quote.ltp = common::number(row, "last_price");
            quote.lastQuantity = common::number(row, "last_quantity");
            quote.volume = common::number(row, "volume");
            quote.openInterest = common::number(row, "oi");
            quote.lastTradeTimeNs =
                parseDateTimeIst(common::text(row, "last_trade_time"));
            quote.timestampNs = parseDateTimeIst(common::text(row, "timestamp"));

            const auto ohlc = row.find("ohlc");
            if (ohlc != row.end() && ohlc->is_object()) {
                quote.open = common::number(*ohlc, "open");
                quote.previousClose = common::number(*ohlc, "close");
                quote.high = common::number(*ohlc, "high");
                quote.low = common::number(*ohlc, "low");
            }

            const auto depth = row.find("depth");
            if (depth != row.end() && depth->is_object()) {
                if (const auto value = depthPrice(*depth, "buy", "price"); value)
                    quote.bid = *value;
                if (const auto value = depthPrice(*depth, "sell", "price"); value)
                    quote.ask = *value;
            }

            if (quote.ltp > 0.0 && std::isfinite(quote.ltp))
                outQuotes.push_back(std::move(quote));
        }
        return true;
    } catch (const std::exception& exception) {
        return fail(std::string("invalid Kite quote response: ") + exception.what());
    }
}

ZerodhaRest::Response ZerodhaRest::downloadInstruments(
    std::string_view exchange, CancelPredicate cancelled,
    long timeoutOverrideSeconds) const {
    Endpoints endpoints;
    {
        std::lock_guard lock(m_mutex);
        endpoints = m_endpoints;
    }
    std::string symbol = upperAscii(exchange);
    const std::string url = endpoints.apiBaseUrl + "/instruments/" + symbol;
    return execute(url, common::RestClient::Method::Get, {}, std::move(cancelled),
                   /*authenticated=*/true, timeoutOverrideSeconds, "text/csv",
                   {{"Accept", "text/csv"}});
}

} // namespace vc::brokers::zerodha
