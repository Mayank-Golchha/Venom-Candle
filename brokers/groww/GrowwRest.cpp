#include "GrowwRest.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>

#include "brokers/common/JsonHelpers.h"
#include "brokers/common/Totp.h"
#include "nlohmann/json.hpp"

#include "GrowwProtocol.h"

namespace vc::brokers::groww {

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
    std::string message = "Groww API error";
    if (!document.is_object()) return message;

    if (const auto error = document.find("error");
        error != document.end() && error->is_object()) {
        const std::string text = common::text(*error, "message");
        if (!text.empty()) message = text;
        const std::string code = common::text(*error, "code");
        if (!code.empty()) message += " [" + code + "]";
        return message;
    }
    if (const std::string text = common::text(document, "message"); !text.empty())
        message = text;
    if (const std::string code = common::text(document, "code"); !code.empty())
        message += " [" + code + "]";
    return message;
}

std::string responseFailure(std::string_view prefix, const GrowwRest::Response& response) {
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

double braceNumber(const std::string& text, std::string_view name) {
    const std::string needle = std::string(name) + ":";
    const std::size_t pos = text.find(needle);
    if (pos == std::string::npos) return 0.0;
    std::size_t cursor = pos + needle.size();
    while (cursor < text.size() &&
           std::isspace(static_cast<unsigned char>(text[cursor])))
        ++cursor;
    char* end = nullptr;
    const double value = std::strtod(text.c_str() + cursor, &end);
    return end != text.c_str() + cursor && std::isfinite(value) ? value : 0.0;
}

// Groww's documented quote example renders `ohlc` as a string with an
// unquoted object. Real payloads may use either shape; accept both.
void parseOhlc(const nlohmann::json& payload, GrowwRest::RestQuote& quote) {
    quote.open = common::number(payload, "open");
    quote.high = common::number(payload, "high");
    quote.low = common::number(payload, "low");
    quote.previousClose = common::number(payload, "close");

    const auto ohlc = payload.find("ohlc");
    if (ohlc == payload.end() || ohlc->is_null()) return;

    if (ohlc->is_object()) {
        if (quote.open <= 0.0) quote.open = common::number(*ohlc, "open");
        if (quote.high <= 0.0) quote.high = common::number(*ohlc, "high");
        if (quote.low <= 0.0) quote.low = common::number(*ohlc, "low");
        if (quote.previousClose <= 0.0) quote.previousClose = common::number(*ohlc, "close");
        return;
    }
    if (!ohlc->is_string()) return;

    const std::string text = ohlc->get<std::string>();
    if (quote.open <= 0.0) quote.open = braceNumber(text, "open");
    if (quote.high <= 0.0) quote.high = braceNumber(text, "high");
    if (quote.low <= 0.0) quote.low = braceNumber(text, "low");
    if (quote.previousClose <= 0.0) quote.previousClose = braceNumber(text, "close");
}

void parseDepthSide(const nlohmann::json& depth, const char* side,
                    std::vector<GrowwRest::RestQuote::DepthLevel>& out) {
    if (!depth.is_object()) return;
    const auto list = depth.find(side);
    if (list == depth.end() || !list->is_array()) return;
    out.reserve(list->size());
    for (const auto& row : *list) {
        if (out.size() >= kMaxDepthLevels) break;
        if (!row.is_object()) continue;
        GrowwRest::RestQuote::DepthLevel level;
        level.price = common::number(row, "price");
        level.quantity = common::number(row, "quantity");
        if (level.quantity <= 0.0) level.quantity = common::number(row, "qty");
        if (level.price > 0.0 && level.quantity > 0.0)
            out.push_back(level);
    }
}

std::string findAccessToken(const nlohmann::json& document) {
    if (!document.is_object()) return {};
    std::string token = common::text(document, "token");
    if (token.empty()) token = common::text(document, "access_token");
    if (token.empty()) token = common::text(document, "accessToken");
    if (token.empty()) {
        const auto payload = document.find("payload");
        if (payload != document.end() && payload->is_object()) {
            token = common::text(*payload, "token");
            if (token.empty()) token = common::text(*payload, "access_token");
            if (token.empty()) token = common::text(*payload, "accessToken");
        }
    }
    return token;
}

bool isFailureStatus(const nlohmann::json& document) {
    const std::string status = upperAscii(common::text(document, "status"));
    return status == "FAILURE" || status == "ERROR" || status == "FAILED";
}

} // namespace

GrowwRest::GrowwRest(Endpoints endpoints) : m_endpoints(std::move(endpoints)) {
    common::RestClient::Options options;
    options.timeoutSeconds = timeoutSeconds;
    options.userAgent = "VenomCandle/1.0";
    m_http.setOptions(std::move(options));
}

GrowwRest::~GrowwRest() {
    std::lock_guard lock(m_mutex);
    common::wipeSecret(m_credentials.apiSecret);
    common::wipeSecret(m_credentials.accessToken);
    common::wipeSecret(m_credentials.totpSecret);
}

void GrowwRest::setCredentials(Credentials credentials) {
    std::lock_guard lock(m_mutex);
    common::wipeSecret(m_credentials.apiSecret);
    common::wipeSecret(m_credentials.accessToken);
    common::wipeSecret(m_credentials.totpSecret);
    m_credentials = std::move(credentials);
}

GrowwRest::Credentials GrowwRest::credentials() const {
    std::lock_guard lock(m_mutex);
    return m_credentials;
}

void GrowwRest::setEndpoints(Endpoints endpoints) {
    std::lock_guard lock(m_mutex);
    m_endpoints = std::move(endpoints);
}

GrowwRest::Endpoints GrowwRest::endpoints() const {
    std::lock_guard lock(m_mutex);
    return m_endpoints;
}

std::string GrowwRest::loginUrl() const {
    std::lock_guard lock(m_mutex);
    return m_endpoints.loginUrl;
}

std::vector<common::RestClient::Header> GrowwRest::authHeaders() const {
    std::lock_guard lock(m_mutex);
    std::vector<common::RestClient::Header> headers;
    if (!m_credentials.accessToken.empty())
        headers.push_back({"Authorization", "Bearer " + m_credentials.accessToken});
    return headers;
}

GrowwRest::Response GrowwRest::execute(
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
        {"Accept", "application/json"},
        {"Content-Type", std::string(contentType)},
        {"X-API-VERSION", "1.0"},
    };
    if (authenticated) {
        auto headers = authHeaders();
        request.headers.insert(request.headers.end(), headers.begin(), headers.end());
    }
    request.headers.insert(request.headers.end(), extraHeaders.begin(),
                           extraHeaders.end());
    return m_http.execute(request, std::move(cancelled));
}

bool GrowwRest::generateAccessToken(CancelPredicate cancelled, std::string* outError) {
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
    if (credentials.apiKey.empty())
        return fail("Groww api_key is required for token generation.");

    nlohmann::json request = nlohmann::json::object();
    if (!credentials.totpSecret.empty()) {
        std::string code;
        std::string totpError;
        if (!common::generateTotp(credentials.totpSecret, code, totpError))
            return fail("Groww TOTP generation failed: " + totpError);
        request["key_type"] = "totp";
        request["totp"] = std::move(code);
    } else {
        if (credentials.apiSecret.empty())
            return fail("Groww api_secret or totp_secret is required for token "
                        "generation.");
        const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(
                                 std::chrono::system_clock::now().time_since_epoch())
                                 .count();
        const std::string timestamp = std::to_string(seconds);
        const std::string checksum = sha256Hex(credentials.apiSecret + timestamp);
        if (checksum.empty())
            return fail("Could not compute the Groww login checksum.");
        request["key_type"] = "approval";
        request["checksum"] = checksum;
        request["timestamp"] = timestamp;
    }

    const Response response = execute(
        endpoints.apiBaseUrl + "/v1/token/api/access",
        common::RestClient::Method::Post, request.dump(), std::move(cancelled),
        /*authenticated=*/false, 0, "application/json",
        {{"Authorization", "Bearer " + credentials.apiKey}});
    if (!response.ok())
        return fail(responseFailure("Groww token request failed", response));
    try {
        const auto document = nlohmann::json::parse(response.body);
        if (!document.is_object()) return fail("Groww token response was not an object.");
        if (isFailureStatus(document)) return fail(providerError(document));
        std::string token = findAccessToken(document);
        if (token.empty())
            return fail("Groww token response did not contain an access token.");
        {
            std::lock_guard lock(m_mutex);
            common::wipeSecret(m_credentials.accessToken);
            m_credentials.accessToken = std::move(token);
        }
        return true;
    } catch (const std::exception& exception) {
        return fail(std::string("invalid Groww token response: ") + exception.what());
    }
}

bool GrowwRest::validateProfile(CancelPredicate cancelled, std::string* outError) const {
    if (outError) outError->clear();
    Endpoints endpoints;
    {
        std::lock_guard lock(m_mutex);
        endpoints = m_endpoints;
    }
    const Response response = execute(endpoints.apiBaseUrl + "/v1/user/detail",
                                      common::RestClient::Method::Get, {},
                                      std::move(cancelled), /*authenticated=*/true);
    if (!response.ok()) {
        if (outError) *outError = responseFailure("Groww profile request failed", response);
        return false;
    }
    try {
        const auto document = nlohmann::json::parse(response.body);
        if (isFailureStatus(document)) {
            if (outError) *outError = providerError(document);
            return false;
        }
    } catch (...) {
        // A 2xx payload that is not JSON still proves the token was accepted.
    }
    return true;
}

bool GrowwRest::history(std::string_view exchange, std::string_view segment,
                        std::string_view growwSymbol, std::string_view interval,
                        std::string_view startTime, std::string_view endTime,
                        std::vector<vc::Candle>& outCandles,
                        CancelPredicate cancelled, std::string* outError) const {
    if (outError) outError->clear();
    const auto fail = [outError](std::string message) {
        if (outError) *outError = std::move(message);
        return false;
    };
    if (growwSymbol.empty()) return fail("Groww history requires a groww symbol.");
    if (interval.empty()) return fail("Groww history requires an interval.");
    if (startTime.empty() || endTime.empty())
        return fail("Groww history requires a date range.");

    Endpoints endpoints;
    {
        std::lock_guard lock(m_mutex);
        endpoints = m_endpoints;
    }

    std::string url = endpoints.apiBaseUrl + "/v1/historical/candles?exchange=";
    url += urlEncode(exchange);
    url += "&segment=";
    url += urlEncode(segment);
    url += "&groww_symbol=";
    url += urlEncode(growwSymbol);
    url += "&start_time=";
    url += urlEncode(startTime);
    url += "&end_time=";
    url += urlEncode(endTime);
    url += "&candle_interval=";
    url += urlEncode(interval);

    const Response response = execute(url, common::RestClient::Method::Get, {},
                                      std::move(cancelled), /*authenticated=*/true);
    if (!response.ok())
        return fail(responseFailure("Groww history request failed", response));
    try {
        const auto document = nlohmann::json::parse(response.body);
        if (!document.is_object()) return fail("Groww history response was not an object.");
        if (isFailureStatus(document)) return fail(providerError(document));
        const auto payload = document.find("payload");
        if (payload == document.end() || !payload->is_object()) return true;
        const auto candles = payload->find("candles");
        if (candles == payload->end() || !candles->is_array()) return true;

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
        return fail(std::string("invalid Groww history response: ") + exception.what());
    }
}

bool GrowwRest::ltp(std::string_view segment,
                    const std::vector<std::string>& exchangeSymbols,
                    std::unordered_map<std::string, double>& out,
                    CancelPredicate cancelled, std::string* outError) const {
    if (outError) outError->clear();
    const auto fail = [outError](std::string message) {
        if (outError) *outError = std::move(message);
        return false;
    };
    if (exchangeSymbols.empty()) return true;
    if (exchangeSymbols.size() > kMaxInstrumentsPerLtpRequest)
        return fail("Groww LTP accepts at most 50 instruments per request.");

    Endpoints endpoints;
    {
        std::lock_guard lock(m_mutex);
        endpoints = m_endpoints;
    }

    std::string url = endpoints.apiBaseUrl + "/v1/live-data/ltp?segment=";
    url += urlEncode(segment);
    url += "&exchange_symbols=";
    for (std::size_t i = 0; i < exchangeSymbols.size(); ++i) {
        if (i != 0) url += ",";
        url += urlEncode(exchangeSymbols[i]);
    }

    const Response response = execute(url, common::RestClient::Method::Get, {},
                                      std::move(cancelled), /*authenticated=*/true);
    if (!response.ok())
        return fail(responseFailure("Groww LTP request failed", response));
    try {
        const auto document = nlohmann::json::parse(response.body);
        if (!document.is_object()) return fail("Groww LTP response was not an object.");
        if (isFailureStatus(document)) return fail(providerError(document));
        const auto payload = document.find("payload");
        if (payload == document.end() || !payload->is_object())
            return fail("Groww LTP response did not contain a payload.");

        std::unordered_map<std::string, double> byUpper;
        byUpper.reserve(exchangeSymbols.size());
        for (const auto& symbol : exchangeSymbols)
            byUpper[upperAscii(symbol)] = 0.0;

        for (auto row = payload->begin(); row != payload->end(); ++row) {
            const std::string key = upperAscii(row.key());
            if (!byUpper.contains(key)) continue;
            double price = 0.0;
            if (row.value().is_number()) price = row.value().get<double>();
            else if (row.value().is_object())
                price = common::number(row.value(), "ltp",
                                       common::number(row.value(), "last_price"));
            if (!std::isfinite(price) || price <= 0.0) continue;
            out[row.key()] = price;
            out[key] = price;
        }
        return true;
    } catch (const std::exception& exception) {
        return fail(std::string("invalid Groww LTP response: ") + exception.what());
    }
}

bool GrowwRest::ohlc(std::string_view segment,
                     const std::vector<std::string>& exchangeSymbols,
                     std::unordered_map<std::string, double>& outClose,
                     CancelPredicate cancelled, std::string* outError) const {
    if (outError) outError->clear();
    const auto fail = [outError](std::string message) {
        if (outError) *outError = std::move(message);
        return false;
    };
    if (exchangeSymbols.empty()) return true;
    if (exchangeSymbols.size() > kMaxInstrumentsPerLtpRequest)
        return fail("Groww OHLC accepts at most 50 instruments per request.");

    Endpoints endpoints;
    {
        std::lock_guard lock(m_mutex);
        endpoints = m_endpoints;
    }

    std::string url = endpoints.apiBaseUrl + "/v1/live-data/ohlc?segment=";
    url += urlEncode(segment);
    url += "&exchange_symbols=";
    for (std::size_t i = 0; i < exchangeSymbols.size(); ++i) {
        if (i != 0) url += ",";
        url += urlEncode(exchangeSymbols[i]);
    }

    const Response response = execute(url, common::RestClient::Method::Get, {},
                                      std::move(cancelled), /*authenticated=*/true);
    if (!response.ok())
        return fail(responseFailure("Groww OHLC request failed", response));
    try {
        const auto document = nlohmann::json::parse(response.body);
        if (!document.is_object()) return fail("Groww OHLC response was not an object.");
        if (isFailureStatus(document)) return fail(providerError(document));
        const auto payload = document.find("payload");
        if (payload == document.end() || !payload->is_object())
            return fail("Groww OHLC response did not contain a payload.");

        std::unordered_map<std::string, bool> wanted;
        wanted.reserve(exchangeSymbols.size());
        for (const auto& symbol : exchangeSymbols)
            wanted[upperAscii(symbol)] = true;

        for (auto row = payload->begin(); row != payload->end(); ++row) {
            const std::string key = upperAscii(row.key());
            if (!wanted.contains(key)) continue;
            double close = 0.0;
            if (row.value().is_string()) {
                close = braceNumber(row.value().get<std::string>(), "close");
            } else if (row.value().is_object()) {
                close = common::number(row.value(), "close");
            }
            if (!std::isfinite(close) || close <= 0.0) continue;
            outClose[row.key()] = close;
            outClose[key] = close;
        }
        return true;
    } catch (const std::exception& exception) {
        return fail(std::string("invalid Groww OHLC response: ") + exception.what());
    }
}

bool GrowwRest::quote(std::string_view exchange, std::string_view segment,
                      std::string_view tradingSymbol, RestQuote& out,
                      CancelPredicate cancelled, std::string* outError) const {
    if (outError) outError->clear();
    const auto fail = [outError](std::string message) {
        if (outError) *outError = std::move(message);
        return false;
    };
    if (tradingSymbol.empty())
        return fail("Groww quote requires a trading symbol.");

    Endpoints endpoints;
    {
        std::lock_guard lock(m_mutex);
        endpoints = m_endpoints;
    }

    std::string url = endpoints.apiBaseUrl + "/v1/live-data/quote?exchange=";
    url += urlEncode(exchange);
    url += "&segment=";
    url += urlEncode(segment);
    url += "&trading_symbol=";
    url += urlEncode(tradingSymbol);

    const Response response = execute(url, common::RestClient::Method::Get, {},
                                      std::move(cancelled), /*authenticated=*/true);
    if (!response.ok())
        return fail(responseFailure("Groww quote request failed", response));
    try {
        const auto document = nlohmann::json::parse(response.body);
        if (!document.is_object()) return fail("Groww quote response was not an object.");
        if (isFailureStatus(document)) return fail(providerError(document));
        const auto payload = document.find("payload");
        if (payload == document.end() || !payload->is_object())
            return fail("Groww quote response did not contain a payload.");

        RestQuote quote;
        quote.exchange = std::string(exchange);
        quote.tradingSymbol = std::string(tradingSymbol);
        quote.ltp = common::number(*payload, "last_price");
        quote.lastQuantity = common::number(*payload, "last_trade_quantity");
        quote.volume = common::number(*payload, "volume");
        quote.openInterest = common::number(*payload, "open_interest");
        quote.lastTradeTimeNs =
            parseEpochMillis(common::text(*payload, "last_trade_time"));
        quote.timestampNs = quote.lastTradeTimeNs;
        parseOhlc(*payload, quote);

        const auto depth = payload->find("depth");
        if (depth != payload->end() && depth->is_object()) {
            parseDepthSide(*depth, "buy", quote.bids);
            parseDepthSide(*depth, "sell", quote.asks);
            if (!quote.bids.empty()) quote.bid = quote.bids.front().price;
            if (!quote.asks.empty()) quote.ask = quote.asks.front().price;
        }
        if (quote.bid <= 0.0) quote.bid = common::number(*payload, "bid_price");
        if (quote.ask <= 0.0) quote.ask = common::number(*payload, "offer_price");

        if (!std::isfinite(quote.ltp)) quote.ltp = 0.0;
        out = std::move(quote);
        return true;
    } catch (const std::exception& exception) {
        return fail(std::string("invalid Groww quote response: ") + exception.what());
    }
}

bool GrowwRest::optionChain(std::string_view exchange, std::string_view underlying,
                            std::string_view expiryDate, OptionChainResult& out,
                            CancelPredicate cancelled, std::string* outError) const {
    if (outError) outError->clear();
    const auto fail = [outError](std::string message) {
        if (outError) *outError = std::move(message);
        return false;
    };
    if (underlying.empty() || expiryDate.empty())
        return fail("Groww option chain requires an underlying and an expiry date.");

    Endpoints endpoints;
    {
        std::lock_guard lock(m_mutex);
        endpoints = m_endpoints;
    }

    std::string url = endpoints.apiBaseUrl + "/v1/option-chain/exchange/";
    url += urlEncode(exchange);
    url += "/underlying/";
    url += urlEncode(underlying);
    url += "?expiry_date=";
    url += urlEncode(expiryDate);

    const Response response = execute(url, common::RestClient::Method::Get, {},
                                      std::move(cancelled), /*authenticated=*/true);
    if (!response.ok())
        return fail(responseFailure("Groww option chain request failed", response));
    try {
        const auto document = nlohmann::json::parse(response.body);
        if (!document.is_object())
            return fail("Groww option chain response was not an object.");
        if (isFailureStatus(document)) return fail(providerError(document));
        const auto payload = document.find("payload");
        if (payload == document.end() || !payload->is_object()) return true;

        OptionChainResult result;
        result.underlyingLtp = common::number(*payload, "underlying_ltp");

        const auto strikes = payload->find("strikes");
        if (strikes == payload->end() || !strikes->is_object()) {
            out = std::move(result);
            return true;
        }

        const auto append = [&](const nlohmann::json& node, vc::OptionRight right,
                                const std::string& strikeText) {
            if (!node.is_object()) return;
            OptionRow row;
            row.tradingSymbol = common::text(node, "trading_symbol");
            row.right = right;
            row.strike = 0.0;
            try { row.strike = std::stod(strikeText); } catch (...) {}
            if (row.strike <= 0.0) {
                const auto strikeNumber = common::optionalDouble(node, "strike_price");
                if (strikeNumber) row.strike = *strikeNumber;
            }
            row.ltp = common::number(node, "ltp");
            row.openInterest = common::number(node, "open_interest");
            row.volume = common::number(node, "volume");
            const auto greeks = node.find("greeks");
            if (greeks != node.end() && greeks->is_object()) {
                row.delta = common::number(*greeks, "delta");
                row.gamma = common::number(*greeks, "gamma");
                row.theta = common::number(*greeks, "theta");
                row.vega = common::number(*greeks, "vega");
                row.rho = common::number(*greeks, "rho");
                row.impliedVolatility = common::number(*greeks, "iv");
                row.hasGreeks = true;
            }
            if (row.strike > 0.0) result.rows.push_back(std::move(row));
        };

        for (auto strike = strikes->begin(); strike != strikes->end(); ++strike) {
            if (!strike.value().is_object()) continue;
            const auto call = strike.value().find("CE");
            if (call != strike.value().end())
                append(*call, vc::OptionRight::Call, strike.key());
            const auto put = strike.value().find("PE");
            if (put != strike.value().end())
                append(*put, vc::OptionRight::Put, strike.key());
        }

        out = std::move(result);
        return true;
    } catch (const std::exception& exception) {
        return fail(std::string("invalid Groww option chain response: ") + exception.what());
    }
}

GrowwRest::Response GrowwRest::downloadInstruments(
    CancelPredicate cancelled, long timeoutOverrideSeconds) const {
    Endpoints endpoints;
    {
        std::lock_guard lock(m_mutex);
        endpoints = m_endpoints;
    }
    return execute(endpoints.instrumentsUrl, common::RestClient::Method::Get, {},
                   std::move(cancelled), /*authenticated=*/false,
                   timeoutOverrideSeconds, "text/csv");
}

} // namespace vc::brokers::groww
