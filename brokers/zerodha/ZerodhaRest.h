// Zerodha Kite Connect v3 REST operations.
//
// The HTTP transport (libcurl/TLS/timeouts/cancellation) is shared through
// brokers/common/RestClient. This file keeps only Kite hosts, endpoints,
// headers, request bodies and response-envelope parsing.
#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "brokers/common/RestClient.h"
#include "data/Candle.h"

namespace vc::brokers::zerodha {

class ZerodhaRest {
public:
    struct Credentials {
        std::string apiKey;
        std::string apiSecret;
        std::string accessToken;
        std::string requestToken;
        std::string userId;
    };

    struct Endpoints {
        std::string apiBaseUrl = "https://api.kite.trade";
        std::string wsUrl = "wss://ws.kite.trade";
        std::string loginUrl = "https://kite.zerodha.com/connect/login";
    };

    using Response = common::RestClient::Response;
    using CancelPredicate = common::RestClient::CancelPredicate;

    struct QuoteRequest {
        std::string exchange; // NSE, NFO, BSE, BFO, MCX, CDS, BCD
        std::string symbol;   // tradingsymbol
    };

    struct RestQuote {
        std::string exchange;
        std::string symbol;
        std::string token;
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
    };

    struct HistoryRequest {
        std::string instrumentToken;
        std::string intervalName;  // minute, 3minute, ..., 60minute, day
        std::string fromDateTime;  // "YYYY-MM-DD HH:MM:SS" IST
        std::string toDateTime;    // "YYYY-MM-DD HH:MM:SS" IST
        bool continuous = false;
        bool openInterest = false;
    };

    ZerodhaRest() : ZerodhaRest(Endpoints{}) {}
    explicit ZerodhaRest(Endpoints endpoints);
    ~ZerodhaRest();

    void setCredentials(Credentials credentials);
    [[nodiscard]] Credentials credentials() const;
    void setEndpoints(Endpoints endpoints);
    [[nodiscard]] Endpoints endpoints() const;

    [[nodiscard]] std::string loginUrl() const;

    long timeoutSeconds = 30;

    // POST /session/token with api_key, request_token and the SHA-256 checksum.
    // A successful exchange stores the returned access_token.
    [[nodiscard]] bool exchangeRequestToken(CancelPredicate cancelled = {},
                                            std::string* outError = nullptr);
    // GET /user/profile; a lightweight token validity check.
    [[nodiscard]] bool validateProfile(CancelPredicate cancelled = {},
                                       std::string* outError = nullptr) const;

    // GET /instruments/historical/:token/:interval. `from`/`to` are IST.
    [[nodiscard]] bool history(const HistoryRequest& request,
                               std::vector<vc::Candle>& outCandles,
                               CancelPredicate cancelled = {},
                               std::string* outError = nullptr) const;

    // GET /quote?i=EXCHANGE:SYMBOL. Up to 500 instruments per call.
    [[nodiscard]] bool quotes(std::span<const QuoteRequest> requests,
                              std::vector<RestQuote>& outQuotes,
                              CancelPredicate cancelled = {},
                              std::string* outError = nullptr) const;

    // Authenticated instrument-master CSV download for one exchange.
    [[nodiscard]] Response downloadInstruments(
        std::string_view exchange,
        CancelPredicate cancelled = {},
        long timeoutOverrideSeconds = 0) const;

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

} // namespace vc::brokers::zerodha
