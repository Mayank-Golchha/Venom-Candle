// Groww Trading API REST operations.
//
// The HTTP transport (libcurl/TLS/timeouts/cancellation) is shared through
// brokers/common/RestClient. This file keeps only Groww hosts, endpoints,
// headers, request bodies and response-envelope parsing.
#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "brokers/common/RestClient.h"
#include "data/Candle.h"
#include "data/OptionChain.h"

namespace vc::brokers::groww {

class GrowwRest {
public:
    struct Credentials {
        std::string apiKey;
        std::string apiSecret;
        std::string accessToken;
        std::string totpSecret; // optional RFC 6238 Base32 secret
        std::string userId;
    };

    struct Endpoints {
        std::string apiBaseUrl = "https://api.groww.in";
        std::string instrumentsUrl =
            "https://growwapi-assets.groww.in/instruments/instrument.csv";
        std::string loginUrl = "https://groww.in/trade-api/api-keys";
    };

    using Response = common::RestClient::Response;
    using CancelPredicate = common::RestClient::CancelPredicate;

    struct RestQuote {
        std::string exchange;
        std::string tradingSymbol;
        std::string growwSymbol;
        double ltp = 0.0;
        double previousClose = 0.0;
        double open = 0.0;
        double high = 0.0;
        double low = 0.0;
        double volume = 0.0;
        double openInterest = 0.0;
        double lastQuantity = 0.0;
        double bid = 0.0;
        double ask = 0.0;
        std::int64_t lastTradeTimeNs = 0;
        std::int64_t timestampNs = 0;
        struct DepthLevel {
            double price = 0.0;
            double quantity = 0.0;
        };
        std::vector<DepthLevel> bids;
        std::vector<DepthLevel> asks;
    };

    struct OptionRow {
        std::string tradingSymbol;
        double strike = 0.0;
        vc::OptionRight right = vc::OptionRight::Call;
        double ltp = 0.0;
        double openInterest = 0.0;
        double volume = 0.0;
        double impliedVolatility = 0.0;
        double delta = 0.0;
        double gamma = 0.0;
        double theta = 0.0;
        double vega = 0.0;
        double rho = 0.0;
        bool hasGreeks = false;
    };

    struct OptionChainResult {
        double underlyingLtp = 0.0;
        std::vector<OptionRow> rows;
    };

    GrowwRest() : GrowwRest(Endpoints{}) {}
    explicit GrowwRest(Endpoints endpoints);
    ~GrowwRest();

    void setCredentials(Credentials credentials);
    [[nodiscard]] Credentials credentials() const;
    void setEndpoints(Endpoints endpoints);
    [[nodiscard]] Endpoints endpoints() const;

    [[nodiscard]] std::string loginUrl() const;

    long timeoutSeconds = 30;

    // POST /v1/token/api/access. Uses the API key + secret checksum, or the
    // configured TOTP secret. A successful exchange stores the access token.
    [[nodiscard]] bool generateAccessToken(CancelPredicate cancelled = {},
                                           std::string* outError = nullptr);
    // GET /v1/user/detail; a lightweight token validity check.
    [[nodiscard]] bool validateProfile(CancelPredicate cancelled = {},
                                       std::string* outError = nullptr) const;

    // GET /v1/historical/candles. `startTime`/`endTime` are IST wall-clock.
    [[nodiscard]] bool history(std::string_view exchange, std::string_view segment,
                               std::string_view growwSymbol,
                               std::string_view interval,
                               std::string_view startTime, std::string_view endTime,
                               std::vector<vc::Candle>& outCandles,
                               CancelPredicate cancelled = {},
                               std::string* outError = nullptr) const;

    // GET /v1/live-data/ltp?segment=...&exchange_symbols=...
    // `exchangeSymbols` are "NSE_RELIANCE" style keys.
    [[nodiscard]] bool ltp(std::string_view segment,
                           const std::vector<std::string>& exchangeSymbols,
                           std::unordered_map<std::string, double>& out,
                           CancelPredicate cancelled = {},
                           std::string* outError = nullptr) const;

    // GET /v1/live-data/ohlc?segment=...&exchange_symbols=...
    // Returns each key's session close (previous close) from the OHLC snapshot.
    [[nodiscard]] bool ohlc(std::string_view segment,
                            const std::vector<std::string>& exchangeSymbols,
                            std::unordered_map<std::string, double>& outClose,
                            CancelPredicate cancelled = {},
                            std::string* outError = nullptr) const;

    // GET /v1/live-data/quote?exchange=...&segment=...&trading_symbol=...
    [[nodiscard]] bool quote(std::string_view exchange, std::string_view segment,
                             std::string_view tradingSymbol, RestQuote& out,
                             CancelPredicate cancelled = {},
                             std::string* outError = nullptr) const;

    // GET /v1/option-chain/exchange/{exchange}/underlying/{underlying}
    [[nodiscard]] bool optionChain(std::string_view exchange,
                                   std::string_view underlying,
                                   std::string_view expiryDate,
                                   OptionChainResult& out,
                                   CancelPredicate cancelled = {},
                                   std::string* outError = nullptr) const;

    // Public instrument CSV (no authentication required).
    [[nodiscard]] Response downloadInstruments(
        CancelPredicate cancelled = {}, long timeoutOverrideSeconds = 0) const;

    [[nodiscard]] std::vector<common::RestClient::Header> authHeaders() const;

private:
    [[nodiscard]] Response execute(
        std::string_view absoluteUrl, common::RestClient::Method method,
        std::string_view body, CancelPredicate cancelled, bool authenticated,
        long timeoutOverrideSeconds = 0,
        std::string_view contentType = "application/json",
        std::vector<common::RestClient::Header> extraHeaders = {}) const;

    Endpoints m_endpoints;
    Credentials m_credentials;
    mutable std::mutex m_mutex;
    common::RestClient m_http;
};

} // namespace vc::brokers::groww
