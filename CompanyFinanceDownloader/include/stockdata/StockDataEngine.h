#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "stockdata/BSEProvider.h"
#include "stockdata/HttpClient.h"
#include "stockdata/NSEProvider.h"
#include "stockdata/StockData.h"

namespace stockdata {

/// Engine-wide configuration. The HTTP settings are passed to the internal HttpClient;
/// per-request toggles live in StockDataRequest.
struct EngineOptions {
    HttpClientOptions http;

    // -- Caching ------------------------------------------------------------
    /// When true the engine installs a response cache on its HttpClient so the providers'
    /// per-endpoint TTLs take effect (quotes 30 s, listings 30 min, XBRL 24 h, ...).
    bool enableCache = true;
    /// Non-empty -> SQLite-backed cache at this path (when built with SQLite3); otherwise the
    /// in-process MemoryCache is used.
    std::string sqliteCachePath;
    /// When true a SQLite cache failure (unavailable build, unwritable path) is swallowed and
    /// the engine falls back to the in-memory cache; when false the constructor throws.
    bool allowCacheFallback = true;

    // -- Hosts --------------------------------------------------------------
    std::string webBase = "https://www.nseindia.in";
    std::string archiveBase = "https://nsearchives.nseindia.in";
    std::string bseApiBase = "https://api.bseindia.com";

    // -- Historical prices --------------------------------------------------
    /// Default look-back when StockDataRequest::historyFrom is empty.
    int defaultHistoryYears = 2;
    /// Calendar-day size of each historical API window. Must stay small enough that the window
    /// holds < 70 trading sessions; windows that still hit the 70-row cap are split in halves.
    int historyChunkDays = 55;
    /// "historyFrom=earliest" walks backwards in historyChunkDays windows and stops after this
    /// many consecutive empty windows.
    int historyEmptyChunksBeforeStop = 4;
    /// Master switch for EOD-bhavcopy backfill of suspected missing sessions (a request can
    /// also disable it via StockDataRequest::archiveBackfill).
    bool enableArchiveBackfill = true;
    /// Upper bound on archive files fetched for backfill during one history call.
    int maxArchiveBackfillDates = 120;

    // -- Fan-out ------------------------------------------------------------
    /// Datasets fetched concurrently by fetchStock(). HttpClient's own maxConcurrentRequests
    /// still bounds actual network calls.
    int maxConcurrentDatasets = 4;

    // -- BSE (opt-in secondary provider; disabled by default because BSE answered 403 to most
    //    automated requests during research) ---------------------------------------------
    bool enableBseFallback = false;

    /// Extra pause after each history API window (politeness; 0 disables). HttpClient already
    /// enforces http.minRequestIntervalMs between request starts.
    long historyWindowPauseMs = 0;
};

/// Progress notification emitted by fetchStock (stage names match dataset names in
/// StockData::datasetSummaries). Callbacks run on the calling thread or on worker threads
/// before the corresponding future is joined; keep them thread-safe and non-blocking.
struct FetchProgress {
    std::string stage;          ///< "quote", "historical", "financials", "history-window", ...
    std::string message;
    int completed = 0;          ///< stages finished so far (fetchStock)
    int total = 0;              ///< stages requested (fetchStock)
    std::string dataset;        ///< dataset name once finished (empty for sub-progress)
    std::string status;         ///< DataStatus string once finished
};
using ProgressCallback = std::function<void(const FetchProgress&)>;

/// Governance bundle exposed by the individual category method fetchGovernance().
struct GovernanceData {
    CreditRatings creditRatings;
    InsiderTrading insiderTrading;
    PledgedData pledgedData;
};

/// Public facade. Typical use:
///
///     StockDataEngine engine;
///     StockData stock = engine.fetchStock("HDFCBANK");
///
/// All methods are safe to call from multiple threads on the same engine. They never throw
/// for network or data errors: inspect each dataset's meta.status.
class StockDataEngine {
public:
    explicit StockDataEngine(EngineOptions options = {});
    ~StockDataEngine();
    StockDataEngine(const StockDataEngine&) = delete;
    StockDataEngine& operator=(const StockDataEngine&) = delete;

    /// Fetches the full default equity profile for `symbol` (no derivatives unless the request
    /// is built explicitly). Wraps the StockDataRequest overload.
    StockData fetchStock(const std::string& symbol, const CancelToken& cancel = nullptr,
                         const ProgressCallback& progress = nullptr);

    /// Fetches every dataset enabled in `request`. Per-category failures are isolated.
    StockData fetchStock(const StockDataRequest& request, const CancelToken& cancel = nullptr,
                         const ProgressCallback& progress = nullptr);

    // -- Individual category methods (always fill the dataset; inspect .meta.status) --------

    /// Live quote for an equity symbol. For index symbols the quote is not applicable and the
    /// returned meta status is Unavailable with an explanatory note.
    QuoteSnapshot fetchQuote(const std::string& symbol, const CancelToken& cancel = nullptr);
    IntradaySeries fetchIntraday(const std::string& symbol, const CancelToken& cancel = nullptr);
    HistoricalPrices fetchHistoricalPrices(const std::string& symbol, const CancelToken& cancel = nullptr);
    HistoricalPrices fetchHistoricalPrices(const std::string& symbol, const std::string& historyFrom,
                                           const std::string& historyTo, bool archiveBackfill = true,
                                           const CancelToken& cancel = nullptr,
                                           const std::function<void(const std::string&)>& progress = nullptr);

    FinancialData fetchFinancials(const std::string& symbol, const CancelToken& cancel = nullptr);
    FinancialData fetchFinancials(const std::string& symbol, int maxXbrl, const CancelToken& cancel = nullptr);

    Announcements fetchAnnouncements(const std::string& symbol, const CancelToken& cancel = nullptr);
    ShareholdingData fetchShareholding(const std::string& symbol, const CancelToken& cancel = nullptr);
    ShareholdingData fetchShareholding(const std::string& symbol, int shareholdingMaxXbrl,
                                       const CancelToken& cancel = nullptr);
    DerivativesData fetchDerivatives(const std::string& symbol, const CancelToken& cancel = nullptr);
    DerivativesData fetchDerivatives(const std::string& symbol, const std::string& expiry,
                                     const CancelToken& cancel = nullptr);
    /// Standalone derivatives pieces: fetch only what you need (no option chain unless requested).
    DerivativeQuotes fetchDerivativeQuotes(const std::string& symbol, const CancelToken& cancel = nullptr);
    DerivativeContracts fetchDerivativeContracts(const std::string& symbol, const CancelToken& cancel = nullptr);
    /// Option chain only. An empty expiry resolves and uses the nearest available expiry.
    OptionChain fetchOptionChain(const std::string& symbol, const CancelToken& cancel = nullptr);
    OptionChain fetchOptionChain(const std::string& symbol, const std::string& expiry,
                                 const CancelToken& cancel = nullptr);

    CorporateActions fetchCorporateActions(const std::string& symbol, const CancelToken& cancel = nullptr);
    BoardMeetings fetchBoardMeetings(const std::string& symbol, const CancelToken& cancel = nullptr);
    EventCalendar fetchEventCalendar(const std::string& symbol, const CancelToken& cancel = nullptr);
    AnnualReports fetchAnnualReports(const std::string& symbol, const CancelToken& cancel = nullptr);
    /// Individual governance datasets.
    CreditRatings fetchCreditRatings(const std::string& symbol, const CancelToken& cancel = nullptr);
    InsiderTrading fetchInsiderTrading(const std::string& symbol, const CancelToken& cancel = nullptr);
    PledgedData fetchPledgedData(const std::string& symbol, const CancelToken& cancel = nullptr);
    /// Bundle convenience: credit ratings + insider trading + pledged shares.
    GovernanceData fetchGovernance(const std::string& symbol, const CancelToken& cancel = nullptr);

    // -- Diagnostics --------------------------------------------------------
    const EngineOptions& options() const { return options_; }
    HttpClient& httpClient();
    NSEProvider& nseProvider();
    BSEProvider& bseProvider();
    /// Human-readable description of the active cache (e.g. "sqlite:/path" or "memory").
    const std::string& cacheDescription() const { return cacheDescription_; }

    /// True when `symbol` is a syntactically valid NSE symbol ([A-Za-z0-9&_-]+, not empty).
    static bool isValidSymbol(const std::string& symbol);
    static std::string normalizeSymbol(const std::string& symbol);

private:
    HistoricalPrices fetchHistoricalInternal(const std::string& symbol, const std::string& fromRaw,
                                             const std::string& toRaw, bool archiveBackfill,
                                             const CancelToken& cancel,
                                             const std::function<void(const std::string&)>& progress);
    QuoteSnapshot fetchQuoteInternal(const std::string& symbol, const std::string& series,
                                     const std::string& bseScripCode, bool allowBse, const CancelToken& cancel);
    FinancialData fetchFinancialsInternal(const std::string& symbol, int maxXbrl, const CancelToken& cancel);
    ShareholdingData fetchShareholdingInternal(const std::string& symbol, int maxXbrl, const std::string& bseScripCode,
                                              bool allowBse, const CancelToken& cancel);
    DerivativesData fetchDerivativesInternal(const std::string& symbol, const std::string& expiry,
                                             bool isIndex, const CancelToken& cancel);
    GovernanceData fetchGovernanceInternal(const std::string& symbol, const CancelToken& cancel);

    static void markInvalidSymbol(DatasetMeta& meta, const std::string& symbol);
    static void applyFailedFetchToStock(StockData& stock, const StockDataRequest& request, const std::string& symbol,
                                        const std::string& error);

    EngineOptions options_;
    std::string cacheDescription_;
    std::shared_ptr<HttpClient> http_;
    std::unique_ptr<NSEProvider> nse_;
    std::unique_ptr<BSEProvider> bse_;
};

}  // namespace stockdata
