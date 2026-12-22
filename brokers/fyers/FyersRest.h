// Fyers v3 REST operations.
//
// The HTTP transport (libcurl/TLS/timeouts/cancellation) is shared through
// brokers/common/RestClient. This file keeps only Fyers hosts, endpoints,
// headers, query/body construction and response-envelope parsing.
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

namespace vc::brokers::fyers {

class FyersRest {
public:
    struct Credentials {
        std::string clientId;     // app id, e.g. "SPXXXXE7-100"
        std::string secretKey;    // app secret
        std::string accessToken;  // full "appId:accessToken" (or bare token)
        std::string refreshToken; // optional daily renewal token
    };

    struct Endpoints {
        std::string apiBaseUrl = "https://api-t1.fyers.in/api/v3";
        std::string dataBaseUrl = "https://api-t1.fyers.in/data";
        std::string tbtUrl = "https://api-t1.fyers.in/indus/home/tbtws";
        std::string cmMasterUrl = "https://public.fyers.in/sym_details/NSE_CM.csv";
        std::string foMasterUrl = "https://public.fyers.in/sym_details/NSE_FO.csv";
        std::string mcxMasterUrl = "https://public.fyers.in/sym_details/MCX_COM.csv";
    };

    using Response = common::RestClient::Response;
    using CancelPredicate = common::RestClient::CancelPredicate;

    struct RestQuote {
        std::string symbol;
        double ltp = 0.0;
        double previousClose = 0.0;
        double bid = 0.0;
        double ask = 0.0;
        std::uint64_t volume = 0;
    };

    FyersRest() : FyersRest(Endpoints{}) {}
    explicit FyersRest(Endpoints endpoints);
    ~FyersRest();

    void setCredentials(Credentials credentials);
    [[nodiscard]] Credentials credentials() const;
    void setEndpoints(Endpoints endpoints);
    [[nodiscard]] Endpoints endpoints() const;

    long timeoutSeconds = 30;

    // Exchanges a one-time authorization code for a daily access token.
    // `appIdHash` is SHA256(clientId + ":" + secretKey), computed here.
    [[nodiscard]] bool exchangeAuthCode(std::string_view authCode,
                                        CancelPredicate cancelled = {},
                                        std::string* outError = nullptr);
    // Renews accessToken with refreshToken.
    [[nodiscard]] bool refreshAccessToken(CancelPredicate cancelled = {},
                                          std::string* outError = nullptr);

    // GET /indus/home/tbtws -> data.socket_url. Returns empty on failure.
    [[nodiscard]] std::string resolveTbtSocketUrl(CancelPredicate cancelled = {},
                                                  std::string* outError = nullptr) const;

    // GET /data/history. Appends parsed candles. `fromSeconds`/`toSeconds` are
    // Unix epoch seconds (date_format=0).
    [[nodiscard]] bool history(std::string_view symbol,
                               std::string_view resolution,
                               std::int64_t fromSeconds,
                               std::int64_t toSeconds,
                               bool continuous,
                               bool openInterest,
                               std::vector<vc::Candle>& outCandles,
                               CancelPredicate cancelled = {},
                               std::string* outError = nullptr) const;

    // GET /data/quotes for up to 50 comma-separated symbols.
    [[nodiscard]] bool quotes(std::span<const std::string> symbols,
                              std::vector<RestQuote>& outQuotes,
                              CancelPredicate cancelled = {},
                              std::string* outError = nullptr) const;

    // GET /data/options-chain-v3. `outDataJson` receives the `data` object.
    [[nodiscard]] bool optionChain(std::string_view underlyingTicker,
                                   int strikeCount,
                                   std::int64_t expirySeconds,
                                   bool greeks,
                                   std::string& outDataJson,
                                   CancelPredicate cancelled = {},
                                   std::string* outError = nullptr) const;

    // Public CSV download (no broker auth required).
    [[nodiscard]] Response downloadSymbolMaster(std::string_view url,
                                                CancelPredicate cancelled = {},
                                                long timeoutOverrideSeconds = 0) const;

    [[nodiscard]] std::string authorizationHeader() const;

private:
    [[nodiscard]] Response execute(std::string_view absoluteUrl,
                                   common::RestClient::Method method,
                                   std::string_view body,
                                   CancelPredicate cancelled,
                                   bool authenticated,
                                   long timeoutOverrideSeconds = 0) const;
    [[nodiscard]] std::string appIdHash() const;

    Endpoints m_endpoints;
    Credentials m_credentials;
    mutable std::mutex m_mutex;
    common::RestClient m_http;
};

} // namespace vc::brokers::fyers
