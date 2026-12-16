// DhanHQ v2 REST operations.
//
// The HTTP transport (libcurl/TLS/timeouts/cancellation) is shared through
// brokers/common/RestClient. This file keeps only Dhan hosts, endpoints,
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
#include "data/OptionChain.h"

#include "DhanProtocol.h"

namespace vc::brokers::dhan {

class DhanRest {
public:
    struct Credentials {
        std::string clientId;
        std::string accessToken;
        std::string pin;
        std::string totpSecret;
    };

    struct Endpoints {
        std::string apiBaseUrl = "https://api.dhan.co/v2";
        std::string authBaseUrl = "https://auth.dhan.co";
        std::string instrumentBaseUrl = "https://api.dhan.co/v2/instrument";
    };

    using Response = common::RestClient::Response;
    using CancelPredicate = common::RestClient::CancelPredicate;

    struct QuoteRequest {
        Segment segment = Segment::NseEq;
        std::string securityId;
    };

    struct RestQuote {
        Segment segment = Segment::NseEq;
        std::string securityId;
        double ltp = 0.0;
        double previousClose = 0.0;
        double open = 0.0;
        double high = 0.0;
        double low = 0.0;
        double volume = 0.0;
        double openInterest = 0.0;
        double bid = 0.0;
        double ask = 0.0;
        double lastQuantity = 0.0;
        std::int64_t lastTradeTimeNs = 0;
    };

    struct HistoryRequest {
        std::string securityId;
        Segment segment = Segment::NseEq;
        std::string instrumentType = "EQUITY";
        bool intraday = true;
        int intervalMinutes = 5;
        std::string fromDate; // YYYY-MM-DD (IST calendar date)
        std::string toDate;   // YYYY-MM-DD, non-inclusive
        bool openInterest = false;
    };

    struct OptionChainEntry {
        double strike = 0.0;
        vc::OptionRight right = vc::OptionRight::Call;
        std::string securityId;
        double ltp = 0.0;
        double averagePrice = 0.0;
        double openInterest = 0.0;
        double oiChange = 0.0;
        double impliedVolatility = 0.0;
        double bid = 0.0;
        double ask = 0.0;
        double volume = 0.0;
        double delta = 0.0;
        double gamma = 0.0;
        double theta = 0.0;
        double vega = 0.0;
        double rho = 0.0;
        bool hasDelta = false;
        bool hasGamma = false;
        bool hasTheta = false;
        bool hasVega = false;
        bool hasRho = false;
    };

    DhanRest() : DhanRest(Endpoints{}) {}
    explicit DhanRest(Endpoints endpoints);
    ~DhanRest();

    void setCredentials(Credentials credentials);
    [[nodiscard]] Credentials credentials() const;
    void setEndpoints(Endpoints endpoints);
    [[nodiscard]] Endpoints endpoints() const;

    long timeoutSeconds = 30;

    // POST /app/generateAccessToken?dhanClientId=&pin=&totp=
    // Requires clientId, pin and totpSecret; stores the returned token.
    [[nodiscard]] bool generateAccessToken(CancelPredicate cancelled = {},
                                           std::string* outError = nullptr);
    // GET /RenewToken using the current access token.
    [[nodiscard]] bool renewAccessToken(CancelPredicate cancelled = {},
                                        std::string* outError = nullptr);
    // GET /profile; a lightweight token validity check.
    [[nodiscard]] bool validateProfile(CancelPredicate cancelled = {},
                                       std::string* outError = nullptr) const;

    // POST /charts/intraday or /charts/historical.
    [[nodiscard]] bool history(const HistoryRequest& request,
                               std::vector<vc::Candle>& outCandles,
                               CancelPredicate cancelled = {},
                               std::string* outError = nullptr) const;

    // POST /marketfeed/quote for up to 1000 instruments per call.
    [[nodiscard]] bool quotes(std::span<const QuoteRequest> requests,
                              std::vector<RestQuote>& outQuotes,
                              CancelPredicate cancelled = {},
                              std::string* outError = nullptr) const;

    // POST /optionchain/expirylist.
    [[nodiscard]] bool optionExpiries(std::string_view securityId, Segment segment,
                                      std::vector<std::int64_t>& outExpiries,
                                      CancelPredicate cancelled = {},
                                      std::string* outError = nullptr) const;

    // POST /optionchain. Returns one entry per call/put strike.
    [[nodiscard]] bool optionChain(std::string_view securityId, Segment segment,
                                   std::string_view expiryDate,
                                   std::vector<OptionChainEntry>& outEntries,
                                   double& underlyingLtp,
                                   CancelPredicate cancelled = {},
                                   std::string* outError = nullptr) const;

    // Public instrument-master CSV download (falls back to an authenticated
    // request if the public endpoint rejects the call).
    [[nodiscard]] Response downloadInstrumentSegment(
        std::string_view segmentName,
        CancelPredicate cancelled = {},
        long timeoutOverrideSeconds = 0) const;

    [[nodiscard]] std::vector<common::RestClient::Header> authHeaders() const;

private:
    [[nodiscard]] Response execute(
        std::string_view absoluteUrl, common::RestClient::Method method,
        std::string_view body, CancelPredicate cancelled, bool authenticated,
        long timeoutOverrideSeconds = 0,
        std::vector<common::RestClient::Header> extraHeaders = {}) const;

    Endpoints m_endpoints;
    Credentials m_credentials;
    mutable std::mutex m_mutex;
    common::RestClient m_http;
};

} // namespace vc::brokers::dhan
