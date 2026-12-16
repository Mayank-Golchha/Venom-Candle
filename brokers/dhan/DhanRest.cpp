#include "DhanRest.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstring>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>

#include "brokers/common/JsonHelpers.h"
#include "brokers/common/Totp.h"
#include "nlohmann/json.hpp"

namespace vc::brokers::dhan {

namespace {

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
    std::string message = "Dhan API error";
    if (document.is_object()) {
        const std::string providerMessage = common::text(document, "errorMessage");
        if (!providerMessage.empty()) message = providerMessage;
        else if (const std::string remarks = common::text(document, "remarks");
                 !remarks.empty())
            message = remarks;
        else if (const std::string text = common::text(document, "message"); !text.empty())
            message = text;
        else if (const std::string error = common::text(document, "error"); !error.empty())
            message = error;

        const std::string code = common::text(document, "errorCode");
        if (!code.empty()) message += " [" + code + "]";
    }
    return message;
}

std::string responseFailure(std::string_view prefix, const DhanRest::Response& response) {
    std::string message(prefix);
    message += ": HTTP " + std::to_string(response.status);
    if (!response.error.empty()) message = std::string(prefix) + ": " + response.error;
    else if (!response.body.empty()) message += " response: " + diagnosticBody(response.body);
    return message;
}

std::optional<std::int64_t> parseSecurityId(std::string_view text) noexcept {
    text = std::string_view(text.data(), text.size());
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())))
        text.remove_prefix(1);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
        text.remove_suffix(1);
    if (text.empty()) return std::nullopt;
    std::int64_t value = 0;
    const auto [ptr, error] =
        std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || ptr != text.data() + text.size()) return std::nullopt;
    return value;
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

const nlohmann::json* findSide(const nlohmann::json& node, const char* lower,
                               const char* upper) {
    auto it = node.find(lower);
    if (it != node.end() && it->is_object()) return &*it;
    it = node.find(upper);
    if (it != node.end() && it->is_object()) return &*it;
    return nullptr;
}

void fillGreeks(const nlohmann::json& node, DhanRest::OptionChainEntry& entry) {
    const auto greeks = node.find("greeks");
    if (greeks == node.end() || !greeks->is_object()) return;
    if (const auto value = common::optionalDouble(*greeks, "delta")) {
        entry.delta = *value;
        entry.hasDelta = true;
    }
    if (const auto value = common::optionalDouble(*greeks, "gamma")) {
        entry.gamma = *value;
        entry.hasGamma = true;
    }
    if (const auto value = common::optionalDouble(*greeks, "theta")) {
        entry.theta = *value;
        entry.hasTheta = true;
    }
    if (const auto value = common::optionalDouble(*greeks, "vega")) {
        entry.vega = *value;
        entry.hasVega = true;
    }
    if (const auto value = common::optionalDouble(*greeks, "rho")) {
        entry.rho = *value;
        entry.hasRho = true;
    }
}

void fillOptionEntry(const nlohmann::json& node, vc::OptionRight right, double strike,
                     DhanRest::OptionChainEntry& entry) {
    entry.strike = strike;
    entry.right = right;
    entry.securityId = common::text(node, "security_id");
    entry.ltp = common::number(node, "last_price");
    entry.averagePrice = common::number(node, "average_price");
    entry.openInterest = common::number(node, "oi");
    entry.oiChange = common::number(node, "oi_change");
    entry.impliedVolatility = common::number(node, "implied_volatility");
    entry.bid = common::number(node, "top_bid_price");
    entry.ask = common::number(node, "top_ask_price");
    entry.volume = common::number(node, "volume");
    fillGreeks(node, entry);
}

} // namespace

DhanRest::DhanRest(Endpoints endpoints) : m_endpoints(std::move(endpoints)) {
    common::RestClient::Options options;
    options.timeoutSeconds = timeoutSeconds;
    options.userAgent = "VenomCandle/1.0";
    m_http.setOptions(std::move(options));
}

DhanRest::~DhanRest() {
    std::lock_guard lock(m_mutex);
    common::wipeSecret(m_credentials.accessToken);
    common::wipeSecret(m_credentials.pin);
    common::wipeSecret(m_credentials.totpSecret);
}

void DhanRest::setCredentials(Credentials credentials) {
    std::lock_guard lock(m_mutex);
    m_credentials = std::move(credentials);
}

DhanRest::Credentials DhanRest::credentials() const {
    std::lock_guard lock(m_mutex);
    return m_credentials;
}

void DhanRest::setEndpoints(Endpoints endpoints) {
    std::lock_guard lock(m_mutex);
    m_endpoints = std::move(endpoints);
}

DhanRest::Endpoints DhanRest::endpoints() const {
    std::lock_guard lock(m_mutex);
    return m_endpoints;
}

std::vector<common::RestClient::Header> DhanRest::authHeaders() const {
    std::lock_guard lock(m_mutex);
    std::vector<common::RestClient::Header> headers;
    if (!m_credentials.accessToken.empty())
        headers.push_back({"access-token", m_credentials.accessToken});
    if (!m_credentials.clientId.empty())
        headers.push_back({"client-id", m_credentials.clientId});
    return headers;
}

DhanRest::Response DhanRest::execute(
    std::string_view absoluteUrl, common::RestClient::Method method,
    std::string_view body, CancelPredicate cancelled, bool authenticated,
    long timeoutOverrideSeconds,
    std::vector<common::RestClient::Header> extraHeaders) const {
    common::RestClient::Request request;
    request.method = method;
    request.pathOrUrl = std::string(absoluteUrl);
    request.body = std::string(body);
    request.timeoutSeconds =
        timeoutOverrideSeconds > 0 ? timeoutOverrideSeconds : timeoutSeconds;
    request.followRedirects = true;
    request.headers = {
        {"Content-Type", "application/json"},
        {"Accept", "application/json"},
    };
    if (authenticated) {
        auto headers = authHeaders();
        request.headers.insert(request.headers.end(), headers.begin(), headers.end());
    }
    request.headers.insert(request.headers.end(), extraHeaders.begin(),
                           extraHeaders.end());
    return m_http.execute(request, std::move(cancelled));
}

bool DhanRest::generateAccessToken(CancelPredicate cancelled, std::string* outError) {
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
    if (credentials.clientId.empty()) return fail("Dhan client_id is required.");
    if (credentials.pin.empty()) return fail("Dhan PIN is required to generate a token.");
    if (credentials.totpSecret.empty())
        return fail("Dhan TOTP secret is required to generate a token.");

    std::string code;
    std::string totpError;
    if (!common::generateTotp(credentials.totpSecret, code, totpError))
        return fail(totpError.empty() ? "Could not generate a Dhan TOTP." : totpError);

    std::string url = endpoints.authBaseUrl;
    url += "/app/generateAccessToken?dhanClientId=";
    url += urlEncode(credentials.clientId);
    url += "&pin=";
    url += urlEncode(credentials.pin);
    url += "&totp=";
    url += urlEncode(code);

    const Response response = execute(url, common::RestClient::Method::Post, {},
                                      std::move(cancelled), /*authenticated=*/false);
    if (!response.ok())
        return fail(responseFailure("Dhan token generation failed", response));
    try {
        const auto document = nlohmann::json::parse(response.body);
        std::string token = common::text(document, "accessToken");
        if (token.empty()) token = common::text(document, "access-token");
        if (token.empty())
            return fail("Dhan token response did not contain an access token.");
        {
            std::lock_guard lock(m_mutex);
            common::wipeSecret(m_credentials.accessToken);
            m_credentials.accessToken = std::move(token);
        }
        return true;
    } catch (const std::exception& exception) {
        return fail(std::string("invalid Dhan token response: ") + exception.what());
    }
}

bool DhanRest::renewAccessToken(CancelPredicate cancelled, std::string* outError) {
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
    if (credentials.accessToken.empty())
        return fail("No Dhan access token is configured to renew.");
    if (credentials.clientId.empty())
        return fail("Dhan client_id is required to renew a token.");

    std::string url = endpoints.apiBaseUrl + "/RenewToken";
    const Response response = execute(
        url, common::RestClient::Method::Get, {}, std::move(cancelled),
        /*authenticated=*/true, 0, {{"dhanClientId", credentials.clientId}});
    if (!response.ok())
        return fail(responseFailure("Dhan token renewal failed", response));
    try {
        const auto document = nlohmann::json::parse(response.body);
        std::string token = common::text(document, "accessToken");
        if (token.empty()) token = common::text(document, "access-token");
        if (token.empty())
            return fail("Dhan renewal response did not contain an access token.");
        {
            std::lock_guard lock(m_mutex);
            common::wipeSecret(m_credentials.accessToken);
            m_credentials.accessToken = std::move(token);
        }
        return true;
    } catch (const std::exception& exception) {
        return fail(std::string("invalid Dhan renewal response: ") + exception.what());
    }
}

bool DhanRest::validateProfile(CancelPredicate cancelled, std::string* outError) const {
    if (outError) outError->clear();
    Endpoints endpoints;
    {
        std::lock_guard lock(m_mutex);
        endpoints = m_endpoints;
    }
    const Response response = execute(endpoints.apiBaseUrl + "/profile",
                                      common::RestClient::Method::Get, {},
                                      std::move(cancelled), /*authenticated=*/true);
    if (!response.ok()) {
        if (outError) *outError = responseFailure("Dhan profile request failed", response);
        return false;
    }
    return true;
}

bool DhanRest::history(const HistoryRequest& request,
                       std::vector<vc::Candle>& outCandles,
                       CancelPredicate cancelled, std::string* outError) const {
    if (outError) outError->clear();
    const auto fail = [outError](std::string message) {
        if (outError) *outError = std::move(message);
        return false;
    };
    if (request.securityId.empty()) return fail("Dhan history requires a security id.");
    if (request.fromDate.empty() || request.toDate.empty())
        return fail("Dhan history requires a date range.");

    Endpoints endpoints;
    {
        std::lock_guard lock(m_mutex);
        endpoints = m_endpoints;
    }

    nlohmann::json body = {
        {"securityId", request.securityId},
        {"exchangeSegment", std::string(segmentName(request.segment))},
        {"instrument", request.instrumentType.empty() ? "EQUITY" : request.instrumentType},
        {"oi", request.openInterest},
        {"fromDate", request.fromDate},
        {"toDate", request.toDate},
    };
    std::string url;
    if (request.intraday) {
        url = endpoints.apiBaseUrl + "/charts/intraday";
        body["interval"] = std::to_string(std::max(1, request.intervalMinutes));
    } else {
        url = endpoints.apiBaseUrl + "/charts/historical";
        body["expiryCode"] = 0;
    }

    const Response response = execute(url, common::RestClient::Method::Post,
                                      body.dump(), std::move(cancelled),
                                      /*authenticated=*/true);
    if (!response.ok())
        return fail(responseFailure("Dhan history request failed", response));
    try {
        auto document = nlohmann::json::parse(response.body);
        if (!document.is_object()) return fail("Dhan history response was not an object.");
        if (document.contains("errorCode") || document.contains("errorMessage"))
            return fail(providerError(document));

        const nlohmann::json* data = &document;
        if (!document.contains("timestamp") && document.contains("data") &&
            document["data"].is_object())
            data = &document["data"];

        const auto timestamps = data->find("timestamp");
        const auto opens = data->find("open");
        const auto highs = data->find("high");
        const auto lows = data->find("low");
        const auto closes = data->find("close");
        if (timestamps == data->end() || !timestamps->is_array()) return true;
        if (opens == data->end() || highs == data->end() || lows == data->end() ||
            closes == data->end())
            return fail("Dhan history response is missing OHLC arrays.");

        const std::size_t count = std::min({timestamps->size(), opens->size(),
                                            highs->size(), lows->size(),
                                            closes->size()});
        const auto volumes = data->find("volume");
        outCandles.reserve(outCandles.size() + count);
        for (std::size_t i = 0; i < count; ++i) {
            const std::int64_t stamp = static_cast<std::int64_t>(numberAt(*timestamps, i));
            if (stamp <= 0) continue;
            vc::Candle candle;
            candle.openTime = stamp > 100'000'000'000ll
                ? stamp * 1'000'000ll : stamp * 1'000'000'000ll;
            candle.open = numberAt(*opens, i);
            candle.high = numberAt(*highs, i);
            candle.low = numberAt(*lows, i);
            candle.close = numberAt(*closes, i);
            if (volumes != data->end() && volumes->is_array())
                candle.volume = numberAt(*volumes, i);
            if (!std::isfinite(candle.open) || !std::isfinite(candle.high) ||
                !std::isfinite(candle.low) || !std::isfinite(candle.close))
                continue;
            outCandles.push_back(candle);
        }
        return true;
    } catch (const std::exception& exception) {
        return fail(std::string("invalid Dhan history response: ") + exception.what());
    }
}

bool DhanRest::quotes(std::span<const QuoteRequest> requests,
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
    nlohmann::json body = nlohmann::json::object();
    for (const auto& request : requests) {
        const auto id = parseSecurityId(request.securityId);
        if (!id) continue;
        const std::string segment = std::string(segmentName(request.segment));
        auto& list = body[segment];
        if (!list.is_array()) list = nlohmann::json::array();
        list.push_back(*id);
        wanted.emplace(wireKey(request.segment, request.securityId), &request);
    }
    if (wanted.empty()) return true;

    const Response response = execute(endpoints.apiBaseUrl + "/marketfeed/quote",
                                      common::RestClient::Method::Post,
                                      body.dump(), std::move(cancelled),
                                      /*authenticated=*/true);
    if (!response.ok())
        return fail(responseFailure("Dhan quote request failed", response));
    try {
        const auto document = nlohmann::json::parse(response.body);
        if (!document.is_object()) return fail("Dhan quote response was not an object.");
        const auto dataIt = document.find("data");
        if (dataIt == document.end() || !dataIt->is_object())
            return fail(providerError(document));

        for (auto segmentIt = dataIt->begin(); segmentIt != dataIt->end(); ++segmentIt) {
            const auto segment = parseSegment(segmentIt.key());
            if (!segment || !segmentIt.value().is_object()) continue;
            for (auto rowIt = segmentIt.value().begin();
                 rowIt != segmentIt.value().end(); ++rowIt) {
                const std::string key = wireKey(*segment, rowIt.key());
                const auto requestIt = wanted.find(key);
                if (requestIt == wanted.end() || !rowIt.value().is_object()) continue;

                const auto& row = rowIt.value();
                RestQuote quote;
                quote.segment = *segment;
                quote.securityId = requestIt->second->securityId;
                quote.ltp = common::number(row, "last_price");
                quote.lastQuantity = common::number(row, "last_quantity");
                quote.volume = common::number(row, "volume");
                quote.openInterest = common::number(row, "oi");
                quote.lastTradeTimeNs =
                    parseDateTimeIst(common::text(row, "last_trade_time"));

                const auto ohlc = row.find("ohlc");
                if (ohlc != row.end() && ohlc->is_object()) {
                    quote.open = common::number(*ohlc, "open");
                    quote.previousClose = common::number(*ohlc, "close");
                    quote.high = common::number(*ohlc, "high");
                    quote.low = common::number(*ohlc, "low");
                }

                const auto depth = row.find("depth");
                if (depth != row.end() && depth->is_object()) {
                    const auto buys = depth->find("buy");
                    if (buys != depth->end() && buys->is_array() && !buys->empty())
                        quote.bid = common::number((*buys)[0], "price");
                    const auto sells = depth->find("sell");
                    if (sells != depth->end() && sells->is_array() && !sells->empty())
                        quote.ask = common::number((*sells)[0], "price");
                }

                if (quote.ltp > 0.0 && std::isfinite(quote.ltp))
                    outQuotes.push_back(std::move(quote));
            }
        }
        return true;
    } catch (const std::exception& exception) {
        return fail(std::string("invalid Dhan quote response: ") + exception.what());
    }
}

bool DhanRest::optionExpiries(std::string_view securityId, Segment segment,
                              std::vector<std::int64_t>& outExpiries,
                              CancelPredicate cancelled, std::string* outError) const {
    if (outError) outError->clear();
    const auto fail = [outError](std::string message) {
        if (outError) *outError = std::move(message);
        return false;
    };
    const auto underlying = parseSecurityId(securityId);
    if (!underlying) return fail("Dhan option expiry list requires a numeric security id.");

    Endpoints endpoints;
    {
        std::lock_guard lock(m_mutex);
        endpoints = m_endpoints;
    }
    const nlohmann::json body = {
        {"UnderlyingScrip", *underlying},
        {"UnderlyingSeg", std::string(segmentName(segment))},
    };
    const Response response = execute(endpoints.apiBaseUrl + "/optionchain/expirylist",
                                      common::RestClient::Method::Post, body.dump(),
                                      std::move(cancelled), /*authenticated=*/true);
    if (!response.ok())
        return fail(responseFailure("Dhan expiry list request failed", response));
    try {
        const auto document = nlohmann::json::parse(response.body);
        if (!document.is_object()) return fail("Dhan expiry response was not an object.");
        if (document.contains("errorCode") || document.contains("errorMessage"))
            return fail(providerError(document));
        const auto data = document.find("data");
        if (data == document.end() || !data->is_array()) return true;
        for (const auto& item : *data) {
            if (!item.is_string()) continue;
            const std::int64_t expiry = parseDateToNs(item.get<std::string>());
            if (expiry > 0) outExpiries.push_back(expiry);
        }
        std::sort(outExpiries.begin(), outExpiries.end());
        outExpiries.erase(std::unique(outExpiries.begin(), outExpiries.end()),
                          outExpiries.end());
        return true;
    } catch (const std::exception& exception) {
        return fail(std::string("invalid Dhan expiry response: ") + exception.what());
    }
}

bool DhanRest::optionChain(std::string_view securityId, Segment segment,
                           std::string_view expiryDate,
                           std::vector<OptionChainEntry>& outEntries,
                           double& underlyingLtp, CancelPredicate cancelled,
                           std::string* outError) const {
    if (outError) outError->clear();
    const auto fail = [outError](std::string message) {
        if (outError) *outError = std::move(message);
        return false;
    };
    const auto underlying = parseSecurityId(securityId);
    if (!underlying) return fail("Dhan option chain requires a numeric security id.");
    if (expiryDate.empty()) return fail("Dhan option chain requires an expiry date.");

    Endpoints endpoints;
    {
        std::lock_guard lock(m_mutex);
        endpoints = m_endpoints;
    }
    const nlohmann::json body = {
        {"UnderlyingScrip", *underlying},
        {"UnderlyingSeg", std::string(segmentName(segment))},
        {"Expiry", std::string(expiryDate)},
    };
    const Response response = execute(endpoints.apiBaseUrl + "/optionchain",
                                      common::RestClient::Method::Post, body.dump(),
                                      std::move(cancelled), /*authenticated=*/true);
    if (!response.ok())
        return fail(responseFailure("Dhan option chain request failed", response));
    try {
        const auto document = nlohmann::json::parse(response.body);
        if (!document.is_object()) return fail("Dhan option chain response was not an object.");
        if (document.contains("errorCode") || document.contains("errorMessage"))
            return fail(providerError(document));
        const auto data = document.find("data");
        if (data == document.end() || !data->is_object()) return true;

        underlyingLtp = common::number(*data, "last_price");
        const auto oc = data->find("oc");
        if (oc == data->end() || !oc->is_object()) return true;

        for (auto strikeIt = oc->begin(); strikeIt != oc->end(); ++strikeIt) {
            double strike = 0.0;
            try {
                strike = std::stod(strikeIt.key());
            } catch (...) {
                continue;
            }
            if (!std::isfinite(strike) || strike <= 0.0) continue;
            if (!strikeIt.value().is_object()) continue;

            if (const nlohmann::json* call =
                    findSide(strikeIt.value(), "ce", "CE")) {
                OptionChainEntry entry;
                fillOptionEntry(*call, vc::OptionRight::Call, strike, entry);
                outEntries.push_back(std::move(entry));
            }
            if (const nlohmann::json* put = findSide(strikeIt.value(), "pe", "PE")) {
                OptionChainEntry entry;
                fillOptionEntry(*put, vc::OptionRight::Put, strike, entry);
                outEntries.push_back(std::move(entry));
            }
        }
        return true;
    } catch (const std::exception& exception) {
        return fail(std::string("invalid Dhan option chain response: ") + exception.what());
    }
}

DhanRest::Response DhanRest::downloadInstrumentSegment(
    std::string_view segment, CancelPredicate cancelled,
    long timeoutOverrideSeconds) const {
    Endpoints endpoints;
    {
        std::lock_guard lock(m_mutex);
        endpoints = m_endpoints;
    }
    const std::string url = endpoints.instrumentBaseUrl + "/" + std::string(segment);
    Response response = execute(url, common::RestClient::Method::Get, {},
                                cancelled, /*authenticated=*/false,
                                timeoutOverrideSeconds);
    if (response.status == 401 || response.status == 403) {
        response = execute(url, common::RestClient::Method::Get, {}, std::move(cancelled),
                           /*authenticated=*/true, timeoutOverrideSeconds);
    }
    return response;
}

} // namespace vc::brokers::dhan
