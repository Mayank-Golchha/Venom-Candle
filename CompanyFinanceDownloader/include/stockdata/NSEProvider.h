#pragma once

#include <string>
#include <vector>

#include "stockdata/HttpClient.h"
#include "stockdata/StockData.h"

namespace stockdata {

/// Result of one historical API window call (used by StockDataEngine's chunking).
struct HistoricalWindowResult {
    DatasetMeta meta;
    std::vector<DailyCandle> candles;
    bool requestFailed = false;  ///< transport/HTTP/parse failure (empty result is not a failure)
};

/// Result of a single-date EOD archive fetch (bhavcopy fallback).
struct BhavcopyResult {
    DatasetMeta meta;
    bool found = false;          ///< symbol was present in the archive file
    bool noFileForDate = false;  ///< archive file does not exist (holiday / not published)
    DailyCandle candle;
};

/// NSE website API provider. All methods are thread-safe as long as the shared HttpClient is
/// (it is); each call sets DatasetMeta on its result and never throws for network errors.
class NSEProvider {
public:
    NSEProvider(HttpClient& http, std::string webBase = "https://www.nseindia.in",
                std::string archiveBase = "https://nsearchives.nseindia.in");

    /// Index/F&O underlyings that are not equity symbols for quote purposes.
    static bool isIndexSymbol(const std::string& symbol);

    struct SymbolMeta {
        bool ok = false;
        std::string isin;
        std::string companyName;
        bool isFno = false;
        bool isIndex = false;
        DatasetMeta meta;
    };

    /// Lightweight /getMetaData lookup (symbol, ISIN, company name, F&O flag).
    SymbolMeta fetchSymbolMeta(const std::string& symbol, const CancelToken& cancel = nullptr);

    QuoteSnapshot fetchQuote(const std::string& symbol, const std::string& series, const CancelToken& cancel = nullptr);
    IntradaySeries fetchIntraday(const std::string& symbol, const std::string& series, const CancelToken& cancel = nullptr);

    HistoricalWindowResult fetchHistoricalWindow(const std::string& symbol, const std::string& series,
                                                 const std::string& fromIso, const std::string& toIso,
                                                 const CancelToken& cancel = nullptr);
    BhavcopyResult fetchBhavcopy(const std::string& dateIso, const std::string& symbol,
                                 const CancelToken& cancel = nullptr);

    FinancialData fetchFinancials(const std::string& symbol, int maxXbrl, const CancelToken& cancel = nullptr);
    ShareholdingData fetchShareholding(const std::string& symbol, int maxXbrl, const CancelToken& cancel = nullptr);
    DerivativesData fetchDerivatives(const std::string& symbol, bool isIndex, const std::string& expiry,
                                     const CancelToken& cancel = nullptr);
    /// Standalone derivatives datasets (also used by fetchDerivatives).
    DerivativeQuotes fetchDerivativeQuotes(const std::string& symbol, bool isIndex,
                                           const CancelToken& cancel = nullptr);
    DerivativeContracts fetchDerivativeContracts(const std::string& symbol, const CancelToken& cancel = nullptr);
    /// When `expiryRequested` is empty the nearest expiry is resolved via fetchDerivativeContracts.
    OptionChain fetchOptionChain(const std::string& symbol, bool isIndex, const std::string& expiryRequested,
                                 const CancelToken& cancel = nullptr);

    Announcements fetchAnnouncements(const std::string& symbol, const std::string& fromRaw, const std::string& toRaw,
                                     const CancelToken& cancel = nullptr);
    CorporateActions fetchCorporateActions(const std::string& symbol, const CancelToken& cancel = nullptr);
    BoardMeetings fetchBoardMeetings(const std::string& symbol, const CancelToken& cancel = nullptr);
    EventCalendar fetchEventCalendar(const std::string& symbol, const CancelToken& cancel = nullptr);
    AnnualReports fetchAnnualReports(const std::string& symbol, const CancelToken& cancel = nullptr);
    CreditRatings fetchCreditRatings(const std::string& symbol, const std::string& isin, const std::string& companyName,
                                     const CancelToken& cancel = nullptr);
    InsiderTrading fetchInsiderTrading(const std::string& symbol, const CancelToken& cancel = nullptr);
    PledgedData fetchPledgedData(const std::string& symbol, const CancelToken& cancel = nullptr);

    const std::string& webBase() const { return webBase_; }
    const std::string& archiveBase() const { return archiveBase_; }

private:
    HttpResponse get(const std::string& url, long cacheTtlSeconds, const CancelToken& cancel,
                     const std::string& accept = "application/json, text/plain, */*");
    /// Option-chain request with a pre-resolved nearest-expiry fallback (used when contract
    /// info was already fetched or embedded in fetchDerivatives).
    OptionChain fetchOptionChainResolved(const std::string& symbol, bool isIndex, const std::string& expiryRequested,
                                         const std::string& nearestExpiry, const CancelToken& cancel);

    HttpClient& http_;
    std::string webBase_;
    std::string archiveBase_;
};

}  // namespace stockdata
