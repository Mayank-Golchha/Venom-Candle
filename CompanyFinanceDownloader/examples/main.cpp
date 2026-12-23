// stockdata_example: runnable demo / inspection CLI for the stockdata engine.
//
// Simplest programmatic use (same three lines as the README):
//
//     StockDataEngine engine;
//     StockData stock = engine.fetchStock("HDFCBANK");
//
// This CLI adds request toggles, progress output and a human-readable summary of every
// dataset's status, counts, provenance and caveats. Live network calls are only made when
// this binary is actually run; the test suite is completely offline.

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "stockdata/StockDataEngine.h"

using namespace stockdata;

namespace {

std::string fmtNum(const std::optional<double>& v, int precision = 2) {
    if (!v) return "-";
    std::ostringstream out;
    out << std::fixed << std::setprecision(precision) << *v;
    return out.str();
}

std::string fmtCrore(const std::optional<double>& inr) {
    if (!inr) return "-";
    std::ostringstream out;
    out << std::fixed << std::setprecision(2) << (*inr / 1e7);
    return out.str();
}

std::string padRight(const std::string& s, std::size_t width) {
    if (s.size() >= width) return s;
    return s + std::string(width - s.size(), ' ');
}

void printUsage() {
    std::cout
        << "Usage: stockdata_example [symbol] [options]\n"
        << "\n"
        << "Fetch comprehensive NSE data (and optionally derivatives) into a strongly typed StockData\n"
        << "object and print every dataset's status, provenance and key values.\n"
        << "\n"
        << "Symbol and request options:\n"
        << "  --symbol <SYM>         Stock/index symbol (positional symbol also accepted)\n"
        << "  --exchange <EX>        Exchange (only NSE is supported; default NSE)\n"
        << "  --series <SERIES>      Quote series (default EQ)\n"
        << "  --from <date>          historyFrom: YYYY-MM-DD, DD-MMM-YYYY or 'earliest' (default: 2y)\n"
        << "  --to <date>            historyTo (default: today IST)\n"
        << "  --intraday             Also fetch the current/last-session 1-day intraday chart\n"
        << "  --derivatives          Also fetch F&O contract quotes, expiries/strikes and option chain\n"
        << "  --expiry <date>        Option expiry (DD-MMM-YYYY, DD-MM-YYYY or YYYY-MM-DD; default nearest)\n"
        << "  --fin-xbrl <n>         financialsMaxXbrl (default 24; -1 = all available)\n"
        << "  --shp-xbrl <n>         shareholdingMaxXbrl (default 8; -1 = all available)\n"
        << "  --allow-bse <scrip>    BSE scrip code for the opt-in BSE shareholding listing fallback\n"
        << "  --no-quote             Disable quote\n"
        << "  --no-history           Disable EOD historical prices (and archive backfill)\n"
        << "  --no-financials        Disable financial results / XBRL\n"
        << "  --no-announcements     Disable corporate announcements\n"
        << "  --no-shareholding      Disable shareholding pattern / SHP XBRL\n"
        << "  --no-corporate         Disable actions, board meetings, event calendar, annual reports\n"
        << "  --no-governance        Disable credit ratings, insider trading, pledged shares\n"
        << "\n"
        << "Engine options:\n"
        << "  --sqlite <path>        Use a persistent SQLite cache at <path> (default: in-memory)\n"
        << "  --no-cache             Disable HTTP response caching\n"
        << "  --max-concurrency <n>  Max datasets fetched concurrently (default 4)\n"
        << "  --min-interval-ms <n>  Minimum spacing between request starts (default 250)\n"
        << "  --quiet                Do not print progress events\n"
        << "  --help                 Show this help\n"
        << "\n"
        << "Exit code: 0 when no requested dataset ended Failed/RateLimited/AccessRestricted/Partial,\n"
        << "2 otherwise (inspect the printed dataset table for details).\n";
}

bool parseLong(const std::string& s, long& out) {
    try {
        std::size_t used = 0;
        const long v = std::stol(s, &used);
        if (used != s.size()) return false;
        out = v;
        return true;
    } catch (...) {
        return false;
    }
}

struct Cli {
    StockDataRequest request;
    std::string symbol;
    bool symbolSet = false;
    bool quiet = false;
    bool enableCache = true;
    bool allowBse = false;
    std::string sqlitePath;
    int maxConcurrency = 4;
    double minIntervalMs = 250.0;
};

void printDatasetTable(const StockData& stock) {
    std::cout << "\nDatasets (" << stock.datasetSummaries().size() << "):\n";
    for (const auto& summary : stock.datasetSummaries()) {
        const DatasetMeta& m = summary.meta;
        if (m.status == DataStatus::NotRequested) {
            std::cout << "  " << padRight(summary.name, 24) << padRight("NotRequested", 17) << "\n";
            if (summary.name == "intraday") {
                std::cout << "      (not requested by default; pass --intraday to include the 1-day chart)\n";
            } else if (summary.name == "derivatives.quotes" || summary.name == "derivatives.contracts" ||
                       summary.name == "derivatives.optionChain") {
                std::cout << "      (not requested; pass --derivatives or use an index symbol such as NIFTY)\n";
            }
            continue;
        }
        std::cout << "  " << padRight(summary.name, 24) << padRight(toString(m.status), 17)
                  << "records=" << m.recordCount << "  cache=" << (m.fromCache ? "yes" : "no")
                  << "  stale=" << (m.stale ? "yes" : "no") << "\n";
        if (!m.retrievedAt.empty()) std::cout << "      retrievedAt : " << m.retrievedAt << "\n";
        if (!m.dataAsOf.empty()) std::cout << "      dataAsOf    : " << m.dataAsOf << "\n";
        if (!m.lastSuccessfulAt.empty()) std::cout << "      lastSuccess : " << m.lastSuccessfulAt << "\n";
        if (!m.sourceUrl.empty()) std::cout << "      sourceUrl   : " << m.sourceUrl << "\n";
        if (!m.notes.empty()) std::cout << "      notes       : " << m.notes << "\n";
        if (!m.error.empty()) std::cout << "      error       : " << m.error << "\n";
    }
}

void printQuote(const QuoteSnapshot& q) {
    if (q.meta.status != DataStatus::Success && q.meta.status != DataStatus::Partial) return;
    std::cout << "\nQuote:\n";
    if (!q.companyName.empty() || !q.symbol.empty()) {
        std::cout << "  " << (q.companyName.empty() ? q.symbol : q.companyName)
                  << " (" << (q.symbol.empty() ? "?" : q.symbol) << ", series " << q.series
                  << ", ISIN " << (q.isin.empty() ? "-" : q.isin) << ")\n";
    }
    std::cout << "  last=" << fmtNum(q.lastPrice) << "  change=" << fmtNum(q.change) << " ("
              << fmtNum(q.pChange) << "%)  prevClose=" << fmtNum(q.previousClose)
              << "  open=" << fmtNum(q.open) << "  high=" << fmtNum(q.dayHigh)
              << "  low=" << fmtNum(q.dayLow) << "  avg=" << fmtNum(q.averagePrice)
              << "  vwap=" << fmtNum(q.vwap) << "\n";
    std::cout << "  volume=" << fmtNum(q.totalTradedVolume, 0) << "  tradedValue(INR)=" << fmtNum(q.totalTradedValue)
              << "  deliveryQty=" << fmtNum(q.deliveryQuantity, 0) << "  delivery%=" << fmtNum(q.deliveryPercent)
              << "\n";
    std::cout << "  marketCap(INR)=" << fmtNum(q.totalMarketCap, 0) << "  freeFloatMktCap(INR)="
              << fmtNum(q.freeFloatMarketCap, 0) << "  faceValue=" << fmtNum(q.faceValue)
              << "  52wHigh=" << fmtNum(q.yearHigh) << "  52wLow=" << fmtNum(q.yearLow) << "\n";
    if (!q.priceBand.empty() || !q.listingDate.empty() || !q.lastUpdateTime.empty()) {
        std::cout << "  priceBand=" << (q.priceBand.empty() ? "-" : q.priceBand) << "  listingDate="
                  << (q.listingDate.empty() ? "-" : q.listingDate) << "  lastUpdateTime="
                  << (q.lastUpdateTime.empty() ? "-" : q.lastUpdateTime) << "\n";
    }
    if (!q.macroSector.empty() || !q.sector.empty() || !q.indexMembership.empty()) {
        std::cout << "  macroSector=" << (q.macroSector.empty() ? "-" : q.macroSector) << "  sector="
                  << (q.sector.empty() ? "-" : q.sector) << "  indices="
                  << (q.indexMembership.empty() ? "-" : q.indexMembership) << "\n";
    }
}

void printHistory(const HistoricalPrices& h) {
    if (h.meta.status != DataStatus::Success && h.meta.status != DataStatus::Partial) return;
    std::cout << "\nHistorical EOD prices:\n";
    std::cout << "  requested " << (h.requestedFrom.empty() ? "-" : h.requestedFrom) << " .. "
              << (h.requestedTo.empty() ? "-" : h.requestedTo) << "  candles=" << h.candles.size()
              << "  span=" << (h.earliestDate.empty() ? "-" : h.earliestDate) << " .. "
              << (h.latestDate.empty() ? "-" : h.latestDate) << "  apiRows=" << h.apiRows
              << "  archiveRows=" << h.archiveRows << "  apiWindows=" << h.apiWindowsRequested
              << " (failed " << h.apiWindowsFailed << ")" << "  truncated=" << (h.truncated ? "true" : "false")
              << "\n";
    if (!h.suspectedMissingSessions.empty()) {
        std::cout << "  suspected missing sessions (" << h.suspectedMissingSessions.size() << "):";
        for (std::size_t i = 0; i < h.suspectedMissingSessions.size() && i < 12; ++i) {
            std::cout << " " << h.suspectedMissingSessions[i];
        }
        if (h.suspectedMissingSessions.size() > 12) std::cout << " ...";
        std::cout << "\n";
    }
    if (!h.failedWindows.empty()) {
        std::cout << "  failed windows:";
        for (const auto& w : h.failedWindows) std::cout << " " << w;
        std::cout << "\n";
    }
    if (h.candles.empty()) return;
    const std::size_t show = std::min<std::size_t>(5, h.candles.size());
    std::cout << "  first " << show << " candle(s) [date series open high low close vwap qty source]:\n";
    for (std::size_t i = 0; i < show; ++i) {
        const DailyCandle& c = h.candles[i];
        std::cout << "    " << c.date << " " << c.series << " open=" << fmtNum(c.open)
                  << " high=" << fmtNum(c.high) << " low=" << fmtNum(c.low) << " close=" << fmtNum(c.close)
                  << " vwap=" << fmtNum(c.vwap) << " qty=" << fmtNum(c.tradedQuantity, 0) << " [" << c.source
                  << "]\n";
    }
    std::cout << "  latest candle: " << h.candles.back().date << " close=" << fmtNum(h.candles.back().close)
              << " [" << h.candles.back().source << "]\n";
}

void printIntraday(const IntradaySeries& s) {
    if (s.meta.status != DataStatus::Success && s.meta.status != DataStatus::Partial) return;
    std::cout << "\nIntraday (1-day chart):\n";
    std::cout << "  identifier=" << (s.identifier.empty() ? "-" : s.identifier) << "  points=" << s.points.size()
              << "  closePrice=" << fmtNum(s.closePrice) << "\n";
    if (!s.points.empty()) {
        std::cout << "  first: " << s.points.front().timestampUtc << " price=" << fmtNum(s.points.front().price,
                  2)
                  << "   last: " << s.points.back().timestampUtc << " price=" << fmtNum(s.points.back().price, 2)
                  << "\n";
    }
}

void printFinancials(const FinancialData& f) {
    auto usable = [](DataStatus s) { return s == DataStatus::Success || s == DataStatus::Partial; };
    if (!usable(f.integratedMeta.status) && !usable(f.legacyMeta.status) && !usable(f.xbrlMeta.status)) {
        return;
    }
    std::cout << "\nFinancial results (canonical logical periods=" << f.canonicalPeriodCount
              << ", listing rows=" << f.filings.size() << ", XBRL parsed=" << f.xbrlDownloaded
              << ", failed=" << f.xbrlFailed << ", truncated=" << (f.truncated ? "true" : "false") << "):\n";
    const auto canonical = canonicalFilings(f);
    const std::size_t show = std::min<std::size_t>(8, canonical.size());
    for (std::size_t i = 0; i < show; ++i) {
        const FinancialStatement& s = *canonical[i];
        std::cout << "  " << s.periodEnd << "  " << padRight(s.basis, 13) << padRight(s.filingNature, 10)
                  << padRight(s.sourceKind, 11) << " seq=" << s.seqId << "  xbrl="
                  << (s.xbrlParsed ? "parsed" : (s.xbrlAvailable ? "notParsed" : "none"))
                  << "  revenue=" << fmtCrore(s.revenue) << "cr  netProfit=" << fmtCrore(s.netProfit)
                  << "cr  EPS=" << fmtNum(s.epsBasic) << "\n";
        if (!s.parseNote.empty()) std::cout << "      note: " << s.parseNote << "\n";
    }
    if (canonical.size() > show) std::cout << "  ... " << (canonical.size() - show) << " more period(s)\n";
    if (!f.filings.empty() && canonical.empty()) {
        std::cout << "  (listing rows present but no canonical periods could be formed)\n";
    }
    std::cout << "  XBRL figures above are converted to INR crore for display only (API values are INR).\n";
}

void printShareholding(const ShareholdingData& s) {
    auto usable = [](DataStatus st) { return st == DataStatus::Success || st == DataStatus::Partial; };
    if (!usable(s.meta.status) && !usable(s.xbrlMeta.status)) return;
    std::cout << "\nShareholding pattern:\n";
    std::cout << "  reports=" << s.reports.size() << "  xbrlParsed=" << s.xbrlDownloaded << "  xbrlFailed="
              << s.xbrlFailed << "  truncated=" << (s.truncated ? "true" : "false") << "\n";
    std::size_t shown = 0;
    for (const auto& r : s.reports) {
        if (!r.xbrlParsed || shown >= 3) continue;
        std::cout << "  " << r.periodEnd << "  recordId=" << r.recordId << "  revised=" << (r.revised ? "yes" : "no")
                  << "  totalShares=" << fmtNum(r.totalShares, 0) << "\n";
        for (const auto& cat : r.summaryCategories) {
            // Values are the raw XBRL "pure" ratios as reported (0.0126 = 1.26%); not multiplied.
            std::cout << "      " << padRight(cat.category, 34) << " shares=" << fmtNum(cat.shares, 0)
                      << "  ratio=" << fmtNum(cat.percentage, 4) << "\n";
        }
        ++shown;
    }
    if (shown == 0 && !s.reports.empty()) {
        const auto& r = s.reports.front();
        std::cout << "  latest listed period " << r.periodEnd << " (recordId=" << r.recordId
                  << ", XBRL not parsed in this limit)\n";
    }
}

void printDerivatives(const DerivativesData& d) {
    auto usable = [](DataStatus st) { return st == DataStatus::Success || st == DataStatus::Partial; };
    if (!usable(d.meta.status) && !usable(d.contractsMeta.status) && !usable(d.chainMeta.status)) return;
    std::cout << "\nDerivatives:\n";
    std::cout << "  symbol=" << d.symbol << "  isIndex=" << (d.isIndex ? "true" : "false")
              << "  contractQuotes=" << d.quotes.size() << "  quotesTimestamp="
              << (d.quotesTimestamp.empty() ? "-" : d.quotesTimestamp) << "\n";
    if (!d.expiryDates.empty()) {
        std::cout << "  expiries(" << d.expiryDates.size() << "):";
        for (std::size_t i = 0; i < d.expiryDates.size() && i < 6; ++i) std::cout << " " << d.expiryDates[i];
        if (d.expiryDates.size() > 6) std::cout << " ...";
        std::cout << "  strikes=" << d.strikePrices.size() << "\n";
    }
    const OptionChain& c = d.optionChain;
    if (!usable(d.chainMeta.status)) return;
    std::cout << "  optionChain: " << c.instrumentKind << " " << c.symbol << " expiry=" << c.expiryDate
              << "  rows=" << c.rows.size() << "  underlying=" << fmtNum(c.underlyingValue)
              << "  timestamp=" << (c.timestamp.empty() ? "-" : c.timestamp) << "\n";
    std::cout << "      CE OI=" << fmtNum(c.totalCeOpenInterest, 0) << "  CE volume=" << fmtNum(c.totalCeVolume, 0)
              << "  PE OI=" << fmtNum(c.totalPeOpenInterest, 0) << "  PE volume=" << fmtNum(c.totalPeVolume, 0)
              << "\n";
    // Show up to five strikes closest to the underlying value.
    std::vector<const OptionChainRow*> rows;
    rows.reserve(c.rows.size());
    for (const auto& r : c.rows) rows.push_back(&r);
    if (c.underlyingValue && !rows.empty()) {
        const double atm = *c.underlyingValue;
        std::sort(rows.begin(), rows.end(), [atm](const OptionChainRow* a, const OptionChainRow* b) {
            return std::abs(a->strikePrice - atm) < std::abs(b->strikePrice - atm);
        });
        std::sort(rows.begin(), rows.begin() + static_cast<std::ptrdiff_t>(std::min<std::size_t>(5, rows.size())),
                  [](const OptionChainRow* a, const OptionChainRow* b) { return a->strikePrice < b->strikePrice; });
    }
    const std::size_t showRows = std::min<std::size_t>(5, rows.size());
    if (showRows > 0) {
        std::cout << "      strikes nearest underlying (strike | CE last/OI | PE last/OI):\n";
        for (std::size_t i = 0; i < showRows; ++i) {
            const OptionChainRow& r = *rows[i];
            std::cout << "        " << fmtNum(r.strikePrice) << " | "
                      << (r.hasCe ? fmtNum(r.ce.lastPrice) + "/" + fmtNum(r.ce.openInterest, 0) : std::string("-"))
                      << " | "
                      << (r.hasPe ? fmtNum(r.pe.lastPrice) + "/" + fmtNum(r.pe.openInterest, 0) : std::string("-"))
                      << "\n";
        }
    }
}

bool isRequested(const DatasetMeta& meta) {
    return meta.status == DataStatus::Success || meta.status == DataStatus::Partial;
}

void printCorporateSamples(const StockData& stock) {
    if (isRequested(stock.announcements.meta) && !stock.announcements.items.empty()) {
        const Announcement& a = stock.announcements.items.front();
        std::cout << "\nLatest announcement: " << a.broadcastAt << "  [" << a.category << "]  "
                  << a.headline << "\n";
    }
    if (isRequested(stock.corporateActions.meta) && !stock.corporateActions.items.empty()) {
        const CorporateAction& a = stock.corporateActions.items.front();
        std::cout << "Latest corporate action: exDate=" << (a.exDate.empty() ? "-" : a.exDate) << "  "
                  << a.subject << "\n";
    }
    if (isRequested(stock.boardMeetings.meta) && !stock.boardMeetings.items.empty()) {
        const BoardMeeting& m = stock.boardMeetings.items.front();
        std::cout << "Board meeting: " << (m.meetingDate.empty() ? "-" : m.meetingDate) << "  " << m.purpose << "\n";
    }
    if (isRequested(stock.creditRatings.meta) && !stock.creditRatings.items.empty()) {
        const CreditRating& c = stock.creditRatings.items.front();
        std::cout << "Credit rating: " << c.rating << " (" << c.outlook << ", " << c.agency << ", "
                  << c.ratingDateRaw << ")\n";
    }
}

}  // namespace

int main(int argc, char** argv) {
    Cli cli;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto needValue = [&](std::string& out) -> bool {
            if (i + 1 >= argc) {
                std::cerr << "Missing value for " << arg << "\n";
                return false;
            }
            out = argv[++i];
            return true;
        };
        auto needLong = [&](long& out) -> bool {
            std::string value;
            if (!needValue(value)) return false;
            if (!parseLong(value, out)) {
                std::cerr << "Invalid integer for " << arg << ": " << value << "\n";
                return false;
            }
            return true;
        };
        if (arg == "--help" || arg == "-h") {
            printUsage();
            return 0;
        } else if (arg == "--symbol") {
            if (!needValue(cli.symbol)) return 1;
            cli.symbolSet = true;
        } else if (arg == "--exchange") {
            if (!needValue(cli.request.exchange)) return 1;
        } else if (arg == "--series") {
            if (!needValue(cli.request.series)) return 1;
        } else if (arg == "--from") {
            if (!needValue(cli.request.historyFrom)) return 1;
        } else if (arg == "--to") {
            if (!needValue(cli.request.historyTo)) return 1;
        } else if (arg == "--intraday") {
            cli.request.includeIntraday = true;
        } else if (arg == "--derivatives") {
            cli.request.includeDerivatives = true;
        } else if (arg == "--expiry") {
            if (!needValue(cli.request.derivativeExpiry)) return 1;
        } else if (arg == "--fin-xbrl") {
            long v = 0;
            if (!needLong(v)) return 1;
            cli.request.financialsMaxXbrl = static_cast<int>(v);
        } else if (arg == "--shp-xbrl") {
            long v = 0;
            if (!needLong(v)) return 1;
            cli.request.shareholdingMaxXbrl = static_cast<int>(v);
        } else if (arg == "--allow-bse") {
            if (!needValue(cli.request.bseScripCode)) return 1;
            cli.allowBse = true;
        } else if (arg == "--no-quote") {
            cli.request.includeQuote = false;
        } else if (arg == "--no-history") {
            cli.request.includeHistoricalPrices = false;
        } else if (arg == "--no-financials") {
            cli.request.includeFinancials = false;
        } else if (arg == "--no-announcements") {
            cli.request.includeAnnouncements = false;
        } else if (arg == "--no-shareholding") {
            cli.request.includeShareholding = false;
        } else if (arg == "--no-corporate") {
            cli.request.includeCorporateActions = false;
        } else if (arg == "--no-governance") {
            cli.request.includeGovernance = false;
        } else if (arg == "--sqlite") {
            if (!needValue(cli.sqlitePath)) return 1;
        } else if (arg == "--no-cache") {
            cli.enableCache = false;
        } else if (arg == "--max-concurrency") {
            long v = 0;
            if (!needLong(v)) return 1;
            cli.maxConcurrency = static_cast<int>(v);
        } else if (arg == "--min-interval-ms") {
            long v = 0;
            if (!needLong(v)) return 1;
            cli.minIntervalMs = static_cast<double>(v);
        } else if (arg == "--quiet") {
            cli.quiet = true;
        } else if (!arg.empty() && arg[0] == '-') {
            std::cerr << "Unknown option: " << arg << "\n\n";
            printUsage();
            return 1;
        } else if (!cli.symbolSet) {
            cli.symbol = arg;
            cli.symbolSet = true;
        } else {
            std::cerr << "Unexpected positional argument: " << arg << "\n";
            return 1;
        }
    }
    if (!cli.symbolSet || cli.symbol.empty()) {
        std::cerr << "A symbol is required (positional or --symbol). Use --help for options.\n";
        return 1;
    }
    cli.request.symbol = cli.symbol;

    EngineOptions options;
    options.enableCache = cli.enableCache;
    options.sqliteCachePath = cli.sqlitePath;
    options.enableBseFallback = cli.allowBse;
    options.maxConcurrentDatasets = cli.maxConcurrency;
    options.http.minRequestIntervalMs = cli.minIntervalMs;
    options.http.defaultReferer = "https://www.nseindia.in/";

    try {
        StockDataEngine engine(options);
        std::cout << "stockdata_example: symbol=" << cli.symbol << " cache=" << engine.cacheDescription()
                  << " bseFallback=" << (cli.allowBse ? "on" : "off") << "\n";
        std::cout << "This performs live HTTP requests to NSE; respecting rate limits is the caller's responsibility.\n";

        std::mutex printMutex;
        ProgressCallback progress;
        if (!cli.quiet) {
            progress = [&printMutex](const FetchProgress& p) {
                std::lock_guard<std::mutex> lock(printMutex);
                std::cout << "[progress] ";
                if (p.stage == "historical-window") {
                    std::cout << p.stage << ": " << p.message << "\n";
                } else if (p.message == "finished" || p.message == "exception") {
                    std::cout << "(" << p.completed << "/" << p.total << ") " << p.stage << " " << p.message;
                    if (!p.status.empty()) std::cout << " status=" << p.status;
                    std::cout << "\n";
                } else {
                    std::cout << "(" << p.completed << "/" << p.total << ") " << p.stage << " " << p.message
                              << "\n";
                }
                std::cout.flush();
            };
        }

        const StockData stock = engine.fetchStock(cli.request, nullptr, progress);
        const HttpClient::Counters counters = engine.httpClient().counters();

        std::cout << "\n=== Result for " << stock.symbol << " (" << stock.exchange << ") ===\n";
        std::cout << "requestedAt=" << stock.requestedAt << "  completedAt=" << stock.completedAt
                  << "  cancelled=" << (stock.cancelled ? "yes" : "no") << "  hasAnyFailure="
                  << (stock.hasAnyFailure() ? "yes" : "no") << "  hasPartial=" << (stock.hasPartial() ? "yes" : "no")
                  << "\n";
        std::cout << "HTTP counters: transportCalls=" << counters.transportCalls
                  << " cacheHits=" << counters.cacheHits << " retries=" << counters.retries
                  << " dedupWaits=" << counters.dedupWaits << "\n";

        printDatasetTable(stock);
        printQuote(stock.quote);
        printHistory(stock.historical);
        printIntraday(stock.intraday);
        printFinancials(stock.financials);
        printShareholding(stock.shareholding);
        printDerivatives(stock.derivatives);
        printCorporateSamples(stock);

        return stock.hasAnyFailure() ? 2 : 0;
    } catch (const std::exception& e) {
        std::cerr << "stockdata_example fatal error: " << e.what() << "\n";
        return 1;
    }
}
