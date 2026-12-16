// Angel One SmartAPI REST operations.
//
// The HTTP transport (libcurl/TLS/timeouts/cancellation) is shared through
// brokers/common/RestClient. This file keeps only SmartAPI endpoints, request
// bodies, headers and response parsing.
#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "brokers/common/RestClient.h"
#include "data/Candle.h" // vc::Candle (not redefined here)

namespace vc::brokers::angelone {

class AngelOneRest {
public:
    struct Credentials {
        std::string apiKey;        // X-PrivateKey
        std::string clientCode;    // Angel One trading account id
        std::string jwtToken;      // Bearer token (login); never hardcoded
        std::string refreshToken;  // optional, for renewal
        std::string feedToken;     // SmartStream feed token
    };

    struct Endpoints {
        std::string restBaseUrl = "https://apiconnect.angelone.in";
        std::string scripMasterUrl =
            "https://margincalculator.angelone.in/OpenAPI_File/files/OpenAPIScripMaster.json";
    };

    struct Response {
        long status = 0;      // HTTP status; 0 if transport error
        std::string body;
        std::vector<std::pair<std::string, std::string>> headers;
        std::string error;    // transport error string; empty on HTTP response
        bool cancelled = false;
    };

    // Cancellation predicate evaluated periodically during transfer.
    using CancelPredicate = std::function<bool()>;

    AngelOneRest() : AngelOneRest(Endpoints{}) {}
    explicit AngelOneRest(Endpoints endpoints);
    ~AngelOneRest();

    void setCredentials(Credentials credentials);
    [[nodiscard]] Credentials credentials() const;
    void setEndpoints(Endpoints endpoints);
    [[nodiscard]] Endpoints endpoints() const;

    // Client identification headers required by SmartAPI (documented; not secrets).
    std::string clientLocalIp = "127.0.0.1";
    std::string clientPublicIp = "127.0.0.1";
    std::string macAddress = "00:00:00:00:00:00";
    long timeoutSeconds = 30;

    // raw requests
    [[nodiscard]] Response get(std::string_view pathOrUrl,
                               CancelPredicate cancelled = {},
                               bool authenticated = true,
                               long timeoutOverrideSeconds = 0) const;
    [[nodiscard]] Response postJson(std::string_view path,
                                    std::string_view jsonBody,
                                    CancelPredicate cancelled = {},
                                    bool authenticated = true) const;

    // ---- SmartAPI operations ---------------------------------------------

    // POST /rest/auth/angelbroking/user/v1/loginByPassword
    // body {clientcode,password,totp}; response data {jwtToken,refreshToken,feedToken}.
    // `password`/`totp` are used only for this call; never stored or logged.
    [[nodiscard]] bool loginWithPassword(const std::string& clientCode,
                                         const std::string& password,
                                         const std::string& totp,
                                         CancelPredicate cancelled = {},
                                         std::string* outError = nullptr);

    // POST /rest/auth/angelbroking/jwt/v1/generateTokens {refreshToken}
    [[nodiscard]] bool renewToken(CancelPredicate cancelled = {});

    // POST /rest/secure/angelbroking/order/v1/searchScrip {exchange,searchscrip}
    // Fills `outExchange`/`outTradingSymbol`/`outToken`. Returns false if none.
    [[nodiscard]] bool searchScrip(const std::string& exchange,
                                   const std::string& searchscrip,
                                   std::string& outExchange,
                                   std::string& outTradingSymbol,
                                   std::string& outToken,
                                   CancelPredicate cancelled = {},
                                   std::string* outError = nullptr) const;

    // POST /rest/secure/angelbroking/historical/v1/getCandleData
    // body {exchange,symboltoken,interval,fromdate,todate}; response data rows
    // [iso8601, open, high, low, close, volume]. `fromIst`/`toIst` are
    // "yyyy-MM-dd HH:mm" IST. `outCandles` appended. Returns false on error.
    [[nodiscard]] bool getCandleData(const std::string& exchange,
                                     const std::string& symbolToken,
                                     const std::string& interval,
                                     const std::string& fromIst,
                                     const std::string& toIst,
                                     std::vector<vc::Candle>& outCandles,
                                     CancelPredicate cancelled = {},
                                     std::string* outError = nullptr) const;

    // GET scrip master (large JSON). Returns raw body. No auth headers.
    [[nodiscard]] Response getScripMaster(CancelPredicate cancelled = {},
                                          long timeoutOverrideSeconds = 120) const;

    // POST /rest/secure/angelbroking/marketData/v1/optionGreek {name,expirydate}
    // expirydate "DDMMMYYYY". `outJson` receives the response `data` array body.
    // (caller parses). Returns false on transport/status error.
    [[nodiscard]] bool optionGreek(const std::string& underlyingName,
                                   const std::string& expiryDateAngelOne,
                                   std::string& outDataJson,
                                   CancelPredicate cancelled = {},
                                   std::string* outError = nullptr) const;

    // POST /rest/secure/angelbroking/market/v1/quote {mode,exchangeTokens}; raw body out.
    [[nodiscard]] Response marketQuote(std::string_view mode,
                                       const std::vector<std::pair<std::string, std::vector<std::string>>>& exchangeTokens,
                                       CancelPredicate cancelled = {}) const;

private:
    [[nodiscard]] common::RestClient::Request makeRequest(
        common::RestClient::Method method,
        std::string_view pathOrUrl,
        std::string_view body,
        bool authenticated,
        long timeoutOverrideSeconds) const;
    [[nodiscard]] Response execute(common::RestClient::Method method,
                                   std::string_view pathOrUrl,
                                   std::string_view body,
                                   CancelPredicate cancelled,
                                   bool authenticated,
                                   long timeoutOverrideSeconds = 0) const;

    Endpoints m_endpoints;
    Credentials m_credentials;
    mutable std::mutex m_mutex;
    common::RestClient m_http;
};

} // namespace vc::brokers::angelone
