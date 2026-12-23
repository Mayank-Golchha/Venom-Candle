#include "stockdata/StockDataEngine.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <thread>
#include <tuple>
#include <utility>

#include "stockdata/NSEParsers.h"
#include "stockdata/Util.h"

namespace stockdata {

namespace {

constexpr std::size_t kHistoryRowCap = 70;  // observed hard cap of the historicalOR API
constexpr const char* kHistoryFloor = "1990-01-01";

// ---------------------------------------------------------------------------
// Status helpers
// ---------------------------------------------------------------------------

void markFailed(DatasetMeta& meta, const std::string& error) {
    meta.status = DataStatus::Failed;
    meta.error = error;
    meta.recordCount = 0;
    meta.retrievedAt = nowIso8601Utc();
}

void markIndexUnavailable(DatasetMeta& meta, const std::string& symbol, const std::string& what) {
    meta = DatasetMeta{};
    meta.status = DataStatus::Unavailable;
    meta.error = what + " is not applicable to index symbol " + symbol;
    meta.notes = "index history/quote endpoints are not implemented; only derivatives are fetched for indices";
    meta.retrievedAt = nowIso8601Utc();
}

bool interruptibleSleepMs(long long ms, const CancelToken& cancel) {
    if (ms <= 0) return !isCancelled(cancel);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < deadline) {
        if (isCancelled(cancel)) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return !isCancelled(cancel);
}

std::optional<std::string> subtractYearsIso(const std::string& iso, int years) {
    if (!isIsoDate(iso)) return std::nullopt;
    int y = std::stoi(iso.substr(0, 4));
    const int m = std::stoi(iso.substr(5, 2));
    int d = std::stoi(iso.substr(8, 2));
    y -= years;
    if (y < 1900) return std::nullopt;
    if (m == 2 && d == 29) {
        const bool leap = (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
        if (!leap) d = 28;
    }
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d", y, m, d);
    return std::string(buf);
}

std::string joinLimited(const std::vector<std::string>& items, std::size_t maxItems) {
    std::string out;
    for (std::size_t i = 0; i < items.size() && i < maxItems; ++i) {
        if (!out.empty()) out += ", ";
        out += items[i];
    }
    if (items.size() > maxItems) out += ", ... (+" + std::to_string(items.size() - maxItems) + " more)";
    return out;
}

/// Missing weekdays in [firstDate, lastDate] grouped into runs of consecutive weekdays.
/// Weekends neither count nor break a run. Only runs of length >= minRun are returned.
std::vector<std::vector<std::string>> missingWeekdayRuns(const std::set<std::string>& haveDates,
                                                         const std::string& firstDate, const std::string& lastDate,
                                                         std::size_t minRun) {
    std::vector<std::vector<std::string>> runs;
    const auto f = epochDay(firstDate);
    const auto l = epochDay(lastDate);
    if (!f || !l || *l < *f) return runs;
    std::vector<std::string> current;
    auto flush = [&]() {
        if (current.size() >= minRun) runs.push_back(current);
        current.clear();
    };
    for (long long d = *f; d <= *l; ++d) {
        const int w = static_cast<int>((((d + 4) % 7) + 7) % 7);  // 0=Sun .. 6=Sat
        if (w == 0 || w == 6) continue;
        const auto ds = fromEpochDay(d);
        if (!ds) continue;
        if (haveDates.count(*ds) == 0) {
            current.push_back(*ds);
        } else {
            flush();
        }
    }
    flush();
    return runs;
}

std::vector<std::string> flattenRuns(const std::vector<std::vector<std::string>>& runs) {
    std::vector<std::string> out;
    for (const auto& run : runs) out.insert(out.end(), run.begin(), run.end());
    return out;
}

void failRequestedDatasets(StockData& stock, const StockDataRequest& request, const std::string& error) {
    const std::string stamp = nowIso8601Utc();
    auto failMeta = [&](DatasetMeta& meta) {
        meta = DatasetMeta{};
        meta.status = DataStatus::Failed;
        meta.error = error;
        meta.retrievedAt = stamp;
    };
    if (request.includeQuote) failMeta(stock.quote.meta);
    if (request.includeIntraday) failMeta(stock.intraday.meta);
    if (request.includeHistoricalPrices) failMeta(stock.historical.meta);
    if (request.includeFinancials) {
        failMeta(stock.financials.integratedMeta);
        failMeta(stock.financials.legacyMeta);
        failMeta(stock.financials.xbrlMeta);
    }
    if (request.includeAnnouncements) failMeta(stock.announcements.meta);
    if (request.includeShareholding) {
        failMeta(stock.shareholding.meta);
        failMeta(stock.shareholding.xbrlMeta);
    }
    if (request.includeCorporateActions) {
        failMeta(stock.corporateActions.meta);
        failMeta(stock.boardMeetings.meta);
        failMeta(stock.eventCalendar.meta);
        failMeta(stock.annualReports.meta);
    }
    if (request.includeGovernance) {
        failMeta(stock.creditRatings.meta);
        failMeta(stock.insiderTrading.meta);
        failMeta(stock.pledgedData.meta);
    }
    if (request.includeDerivatives) {
        failMeta(stock.derivatives.meta);
        failMeta(stock.derivatives.contractsMeta);
        failMeta(stock.derivatives.chainMeta);
    }
}

/// Marks still-NotRequested datasets of a stage Failed after an unexpected exception.
void markStageException(StockData& stock, const std::string& stage, const std::string& error) {
    auto failPending = [&](DatasetMeta& meta) {
        if (meta.status == DataStatus::NotRequested) markFailed(meta, "unexpected exception: " + error);
    };
    const std::string msg = error.empty() ? "unknown exception" : error;
    if (stage == "quote") {
        failPending(stock.quote.meta);
    } else if (stage == "intraday") {
        failPending(stock.intraday.meta);
    } else if (stage == "historical") {
        failPending(stock.historical.meta);
    } else if (stage == "financials") {
        failPending(stock.financials.integratedMeta);
        failPending(stock.financials.legacyMeta);
        failPending(stock.financials.xbrlMeta);
    } else if (stage == "announcements") {
        failPending(stock.announcements.meta);
    } else if (stage == "shareholding") {
        failPending(stock.shareholding.meta);
        failPending(stock.shareholding.xbrlMeta);
    } else if (stage == "derivatives") {
        failPending(stock.derivatives.meta);
        failPending(stock.derivatives.contractsMeta);
        failPending(stock.derivatives.chainMeta);
    } else if (stage == "corporate") {
        failPending(stock.corporateActions.meta);
        failPending(stock.boardMeetings.meta);
        failPending(stock.eventCalendar.meta);
        failPending(stock.annualReports.meta);
    } else if (stage == "governance") {
        failPending(stock.creditRatings.meta);
        failPending(stock.insiderTrading.meta);
        failPending(stock.pledgedData.meta);
    }
}

void markIndexBundleUnavailable(std::initializer_list<DatasetMeta*> metas, const std::string& symbol,
                                const std::string& what) {
    for (DatasetMeta* meta : metas) markIndexUnavailable(*meta, symbol, what);
}

}  // namespace

// ---------------------------------------------------------------------------
// Construction
// ---------------------------------------------------------------------------

StockDataEngine::StockDataEngine(EngineOptions options) : options_(std::move(options)) {
    if (options_.historyChunkDays < 1) options_.historyChunkDays = 1;
    if (options_.historyChunkDays > 120) options_.historyChunkDays = 120;
    if (options_.historyEmptyChunksBeforeStop < 1) options_.historyEmptyChunksBeforeStop = 1;
    if (options_.defaultHistoryYears < 1) options_.defaultHistoryYears = 1;
    if (options_.maxConcurrentDatasets < 1) options_.maxConcurrentDatasets = 1;
    if (options_.maxArchiveBackfillDates < 0) options_.maxArchiveBackfillDates = 0;

    HttpClientOptions httpOptions = options_.http;
    if (httpOptions.defaultReferer.empty()) httpOptions.defaultReferer = "https://www.nseindia.in/";
    if (!options_.enableCache) {
        httpOptions.enableCache = false;
    } else {
        httpOptions.enableCache = true;
    }

    std::shared_ptr<ICache> cache;
    if (!options_.enableCache) {
        cacheDescription_ = "disabled";
    } else if (!trim(options_.sqliteCachePath).empty()) {
        auto sqlite = std::make_shared<SqliteCache>(options_.sqliteCachePath);
        if (sqlite->available()) {
            cache = sqlite;
            cacheDescription_ = "sqlite:" + options_.sqliteCachePath;
        } else {
            const std::string err = sqlite->lastError().empty() ? "unknown error" : sqlite->lastError();
            if (!options_.allowCacheFallback) {
                throw std::runtime_error("SQLite cache unavailable at '" + options_.sqliteCachePath + "': " + err);
            }
            cacheDescription_ = "memory (SQLite cache unavailable: " + err + ")";
        }
    } else {
        cacheDescription_ = "memory";
    }

    http_ = std::make_shared<HttpClient>(httpOptions, nullptr, cache);
    nse_ = std::make_unique<NSEProvider>(*http_, options_.webBase, options_.archiveBase);
    bse_ = std::make_unique<BSEProvider>(*http_, options_.bseApiBase);
}

StockDataEngine::~StockDataEngine() = default;

HttpClient& StockDataEngine::httpClient() { return *http_; }
NSEProvider& StockDataEngine::nseProvider() { return *nse_; }
BSEProvider& StockDataEngine::bseProvider() { return *bse_; }

std::string StockDataEngine::normalizeSymbol(const std::string& symbol) {
    return toUpper(trim(stripBom(symbol)));
}

bool StockDataEngine::isValidSymbol(const std::string& symbol) {
    if (symbol.empty() || symbol.size() > 40) return false;
    if (!std::isalnum(static_cast<unsigned char>(symbol.front()))) return false;
    bool hasAlnum = false;
    for (unsigned char c : symbol) {
        if (std::isalnum(c)) {
            hasAlnum = true;
        } else if (c != '&' && c != '_' && c != '-') {
            return false;
        }
    }
    return hasAlnum;
}

// ---------------------------------------------------------------------------
// Quote / intraday
// ---------------------------------------------------------------------------

QuoteSnapshot StockDataEngine::fetchQuoteInternal(const std::string& symbol, const std::string& series,
                                                  const std::string& bseScripCode, bool allowBse,
                                                  const CancelToken& cancel) {
    QuoteSnapshot q;
    if (NSEProvider::isIndexSymbol(symbol)) {
        markIndexUnavailable(q.meta, symbol, "equity quote");
        q.symbol = symbol;
        return q;
    }
    const std::string useSeries = trim(series).empty() ? std::string("EQ") : toUpper(trim(series));
    q = nse_->fetchQuote(symbol, useSeries, cancel);
    if (allowBse && !trim(bseScripCode).empty() && !hasUsableData(q.meta.status)) {
        // Research found no verified BSE quote route (BSE's probed routes cover shareholding,
        // announcements and results, and most automated calls returned 403). We therefore never
        // fill QuoteSnapshot price fields from BSE.
        const std::string note = "BSE quote fallback requested for scrip " + trim(bseScripCode) +
                                 " but no verified BSE quote endpoint exists; NSE quote result kept unchanged";
        q.meta.notes = q.meta.notes.empty() ? note : q.meta.notes + "; " + note;
    }
    return q;
}

IntradaySeries StockDataEngine::fetchIntraday(const std::string& symbolRaw, const CancelToken& cancel) {
    IntradaySeries out;
    const std::string symbol = normalizeSymbol(symbolRaw);
    if (!isValidSymbol(symbol)) {
        markFailed(out.meta, "invalid symbol: '" + symbolRaw + "'");
        return out;
    }
    if (NSEProvider::isIndexSymbol(symbol)) {
        markIndexUnavailable(out.meta, symbol, "intraday series");
        return out;
    }
    return nse_->fetchIntraday(symbol, "EQ", cancel);
}

QuoteSnapshot StockDataEngine::fetchQuote(const std::string& symbolRaw, const CancelToken& cancel) {
    const std::string symbol = normalizeSymbol(symbolRaw);
    if (!isValidSymbol(symbol)) {
        QuoteSnapshot q;
        q.symbol = symbol;
        markFailed(q.meta, "invalid symbol: '" + symbolRaw + "'");
        return q;
    }
    return fetchQuoteInternal(symbol, "EQ", "", false, cancel);
}

// ---------------------------------------------------------------------------
// Historical prices (chunked API + archive backfill)
// ---------------------------------------------------------------------------

HistoricalPrices StockDataEngine::fetchHistoricalPrices(const std::string& symbolRaw, const CancelToken& cancel) {
    return fetchHistoricalPrices(symbolRaw, std::string(), std::string(), options_.enableArchiveBackfill, cancel,
                                 nullptr);
}

HistoricalPrices StockDataEngine::fetchHistoricalPrices(const std::string& symbolRaw, const std::string& historyFrom,
                                                        const std::string& historyTo, bool archiveBackfill,
                                                        const CancelToken& cancel,
                                                        const std::function<void(const std::string&)>& progress) {
    HistoricalPrices out;
    const std::string symbol = normalizeSymbol(symbolRaw);
    out.symbol = symbol;
    if (!isValidSymbol(symbol)) {
        markFailed(out.meta, "invalid symbol: '" + symbolRaw + "'");
        return out;
    }
    if (NSEProvider::isIndexSymbol(symbol)) {
        markIndexUnavailable(out.meta, symbol, "historical prices");
        return out;
    }
    return fetchHistoricalInternal(symbol, historyFrom, historyTo, archiveBackfill && options_.enableArchiveBackfill,
                                   cancel, progress);
}

HistoricalPrices StockDataEngine::fetchHistoricalInternal(const std::string& symbol, const std::string& fromRaw,
                                                          const std::string& toRaw, bool archiveBackfill,
                                                          const CancelToken& cancel,
                                                          const std::function<void(const std::string&)>& progress) {
    HistoricalPrices out;
    out.symbol = symbol;

    // ---- 1. Resolve the requested date range -----------------------------------------------
    const std::string toArg = trim(toRaw);
    std::string to;
    if (toArg.empty()) {
        to = todayIst();
    } else {
        auto iso = normalizeDate(toArg);
        if (!iso) {
            markFailed(out.meta, "invalid historyTo date: '" + toRaw + "' (expected YYYY-MM-DD or DD-MMM-YYYY)");
            return out;
        }
        to = *iso;
    }

    const std::string fromArg = trim(fromRaw);
    bool probeEarliest = false;
    std::string from;
    if (fromArg.empty()) {
        auto def = subtractYearsIso(to, options_.defaultHistoryYears);
        if (!def) {
            markFailed(out.meta, "cannot compute default historyFrom (defaultHistoryYears=" +
                                     std::to_string(options_.defaultHistoryYears) + ") for historyTo " + to);
            return out;
        }
        from = *def;
    } else if (toLower(fromArg) == "earliest") {
        probeEarliest = true;
        from = kHistoryFloor;
    } else {
        auto iso = normalizeDate(fromArg);
        if (!iso) {
            markFailed(out.meta, "invalid historyFrom date: '" + fromRaw + "' (expected YYYY-MM-DD, DD-MMM-YYYY or 'earliest')");
            return out;
        }
        from = *iso;
    }
    if (from > to) {
        markFailed(out.meta, "historyFrom (" + from + ") is after historyTo (" + to + ")");
        return out;
    }

    out.requestedTo = to;
    out.requestedFrom = from;

    // ---- 2. Chunked API acquisition ---------------------------------------------------------
    const int chunkDays = options_.historyChunkDays;
    std::map<std::string, DailyCandle> byKey;  // "date|series" -> candle
    std::vector<std::string> failedWindows;
    std::size_t apiWindowsRequested = 0;
    std::size_t apiWindowsFailed = 0;
    std::size_t capLockedWindows = 0;
    DataStatus firstFailStatus = DataStatus::Failed;
    std::string firstFailError;
    std::string firstSourceUrl;

    auto notify = [&](const std::string& message) {
        if (!progress) return;
        try {
            progress(message);
        } catch (...) {
        }
    };

    // Returns rows accepted from this window, or -1 when the window request failed.
    std::function<long long(const std::string&, const std::string&, int)> fetchWindow =
        [&](const std::string& wFrom, const std::string& wTo, int depth) -> long long {
        if (isCancelled(cancel)) return 0;
        const std::string label = wFrom + ".." + wTo;
        ++apiWindowsRequested;
        HistoricalWindowResult w = nse_->fetchHistoricalWindow(symbol, "ALL", wFrom, wTo, cancel);
        if (firstSourceUrl.empty()) firstSourceUrl = w.meta.sourceUrl;
        if (options_.historyWindowPauseMs > 0) interruptibleSleepMs(options_.historyWindowPauseMs, cancel);
        if (w.requestFailed) {
            ++apiWindowsFailed;
            failedWindows.push_back(label);
            if (firstFailError.empty()) {
                firstFailStatus = w.meta.status;
                firstFailError = w.meta.error.empty() ? ("window " + label + " failed") : w.meta.error;
            }
            notify("window " + label + " failed: " + (w.meta.error.empty() ? "error" : w.meta.error));
            return -1;
        }
        if (isCancelled(cancel)) {
            notify("cancelled");
            return 0;
        }
        const auto f = epochDay(wFrom);
        const auto t = epochDay(wTo);
        if (w.candles.size() >= kHistoryRowCap && f && t && *f < *t) {
            // The API returned its hard cap of 70 rows: this window is incomplete. Split it in
            // halves until every sub-window returns fewer than 70 rows.
            const long long mid = *f + (*t - *f) / 2;
            const auto leftEnd = fromEpochDay(mid);
            const auto rightStart = fromEpochDay(mid + 1);
            long long rows = 0;
            if (leftEnd) {
                const long long n = fetchWindow(wFrom, *leftEnd, depth + 1);
                if (n > 0) rows += n;
            }
            if (rightStart) {
                const long long n = fetchWindow(*rightStart, wTo, depth + 1);
                if (n > 0) rows += n;
            }
            return rows;
        }
        if (w.candles.size() >= kHistoryRowCap) ++capLockedWindows;  // single-day window at cap
        for (const DailyCandle& c : w.candles) {
            const std::string key = c.date + "|" + c.series;
            if (byKey.find(key) == byKey.end()) {
                DailyCandle stored = c;
                if (stored.source.empty()) stored.source = "nse.historicalOR";
                byKey.emplace(key, std::move(stored));
            }
        }
        notify("window " + label + ": " + std::to_string(w.candles.size()) + " rows");
        return static_cast<long long>(w.candles.size());
    };

    if (!probeEarliest) {
        std::string cursor = from;
        while (cursor <= to && !isCancelled(cancel)) {
            const std::string winEndFull = addDays(cursor, chunkDays - 1);
            const std::string winEnd = winEndFull > to ? to : winEndFull;
            fetchWindow(cursor, winEnd, 0);
            if (winEnd >= to) break;
            cursor = addDays(winEnd, 1);
        }
    } else {
        // Walk backwards from `to` in chunkDay windows; stop after N consecutive empty windows
        // or when the floor is reached. `truncated` is true when probing stopped early.
        std::string cursorEnd = to;
        std::string lowestAttempted = to;
        int emptyRun = 0;
        bool stoppedForEmpty = false;
        const auto floor = epochDay(kHistoryFloor);
        while (!isCancelled(cancel)) {
            const auto ce = epochDay(cursorEnd);
            if (!ce || !floor || *ce < *floor) break;
            std::string winStart = addDays(cursorEnd, -(chunkDays - 1));
            const auto ws = epochDay(winStart);
            if (!ws || *ws < *floor) winStart = kHistoryFloor;
            lowestAttempted = winStart;
            const long long rows = fetchWindow(winStart, cursorEnd, 0);
            if (rows == 0) {
                ++emptyRun;
                if (emptyRun >= options_.historyEmptyChunksBeforeStop) {
                    stoppedForEmpty = true;
                    break;
                }
            } else if (rows > 0) {
                emptyRun = 0;
            }
            if (winStart <= kHistoryFloor) break;
            cursorEnd = addDays(winStart, -1);
        }
        out.requestedFrom = lowestAttempted;
        out.truncated = stoppedForEmpty && lowestAttempted > kHistoryFloor;
    }

    out.apiWindowsRequested = apiWindowsRequested;
    out.apiWindowsFailed = apiWindowsFailed;
    out.failedWindows = failedWindows;

    auto rebuildCandles = [&]() {
        out.candles.clear();
        out.candles.reserve(byKey.size());
        for (auto& kv : byKey) out.candles.push_back(kv.second);
        std::sort(out.candles.begin(), out.candles.end(), [](const DailyCandle& a, const DailyCandle& b) {
            if (a.date != b.date) return a.date < b.date;
            return a.series < b.series;
        });
    };
    rebuildCandles();

    // ---- 3. Suspected missing sessions + archive backfill -----------------------------------
    bool cancelledDuringBackfill = false;
    bool backfillBudgetExceeded = false;
    bool backfillAttempted = false;
    std::size_t backfillCandidates = 0;
    std::size_t backfillDownloaded = 0;
    std::vector<std::string> backfillFailures;
    std::vector<std::string> initialMissing;
    std::vector<std::string> finalMissing;

    if (!out.candles.empty()) {
        out.earliestDate = out.candles.front().date;
        out.latestDate = out.candles.back().date;
        std::set<std::string> haveDates;
        for (const auto& c : out.candles) haveDates.insert(c.date);
        auto runs = missingWeekdayRuns(haveDates, out.earliestDate, out.latestDate, 3);
        initialMissing = flattenRuns(runs);

        if (archiveBackfill && !initialMissing.empty() && !isCancelled(cancel)) {
            backfillAttempted = true;
            std::size_t budget = static_cast<std::size_t>(options_.maxArchiveBackfillDates);
            for (const std::string& date : initialMissing) {
                if (isCancelled(cancel)) {
                    cancelledDuringBackfill = true;
                    break;
                }
                if (backfillCandidates >= budget) {
                    backfillBudgetExceeded = true;
                    break;
                }
                ++backfillCandidates;
                BhavcopyResult b = nse_->fetchBhavcopy(date, symbol, cancel);
                if (isCancelled(cancel) && !b.found) {
                    cancelledDuringBackfill = true;
                    break;
                }
                if (b.found) {
                    const std::string key = b.candle.date + "|" + b.candle.series;
                    if (byKey.find(key) == byKey.end()) {
                        DailyCandle stored = b.candle;
                        if (stored.source.empty()) stored.source = "nse.archive";
                        byKey.emplace(key, std::move(stored));
                        ++backfillDownloaded;
                    }
                } else if (b.meta.status == DataStatus::Failed || b.meta.status == DataStatus::RateLimited ||
                           b.meta.status == DataStatus::AccessRestricted) {
                    backfillFailures.push_back(date + " (" + (b.meta.error.empty() ? toString(b.meta.status) : b.meta.error) + ")");
                }
                // noFileForDate -> non-trading day (404/410); Empty -> symbol absent that day.
                notify("archive " + date + (b.found ? ": candle added" : (b.noFileForDate ? ": no file (holiday?)" : ": no candle")));
            }
            if (byKey.size() != out.candles.size()) rebuildCandles();
            if (!out.candles.empty()) {
                out.earliestDate = out.candles.front().date;
                out.latestDate = out.candles.back().date;
            }
        }

        std::set<std::string> finalHave;
        for (const auto& c : out.candles) finalHave.insert(c.date);
        finalMissing = flattenRuns(missingWeekdayRuns(finalHave, out.earliestDate, out.latestDate, 3));
        out.suspectedMissingSessions = finalMissing;
    }

    for (const auto& c : out.candles) {
        if (startsWith(c.source, "nse.archive")) ++out.archiveRows;
        else ++out.apiRows;
    }

    // ---- 4. Metadata / status ---------------------------------------------------------------
    const std::string now = nowIso8601Utc();
    DatasetMeta& meta = out.meta;
    meta.sourceUrl = firstSourceUrl;
    meta.retrievedAt = now;
    meta.recordCount = out.candles.size();
    meta.dataAsOf = out.candles.empty() ? std::string() : out.candles.back().date;

    std::string notes = "window " + std::to_string(chunkDays) + "d: " + std::to_string(apiWindowsRequested) +
                        " API window(s), " + std::to_string(apiWindowsFailed) + " failed; rows: " +
                        std::to_string(out.apiRows) + " API, " + std::to_string(out.archiveRows) + " archive";
    if (probeEarliest) {
        notes += "; historyFrom=earliest probed back to " + out.requestedFrom +
                 (out.truncated ? " (stopped after empty windows; earlier history not fully probed)" : " (floor reached)");
    }
    if (!initialMissing.empty()) {
        if (backfillAttempted) {
            notes += "; archive backfill: " + std::to_string(backfillCandidates) + " candidate session(s), " +
                     std::to_string(backfillDownloaded) + " candle(s) added, " + std::to_string(backfillFailures.size()) +
                     " failed";
            if (backfillBudgetExceeded) notes += ", budget " + std::to_string(options_.maxArchiveBackfillDates) + " reached";
        } else if (!archiveBackfill) {
            notes += "; archive backfill disabled";
        }
    }
    if (!finalMissing.empty()) {
        notes += "; " + std::to_string(finalMissing.size()) +
                 " weekday session(s) without a candle remain in suspectedMissingSessions (may include exchange holidays)";
    }
    if (capLockedWindows > 0) {
        notes += "; " + std::to_string(capLockedWindows) +
                 " single-day window(s) returned the 70-row cap (possible extra series rows)";
    }
    if (!failedWindows.empty()) notes += "; failed windows: " + joinLimited(failedWindows, 5);
    meta.notes = notes;

    const bool haveRows = !out.candles.empty();
    if (isCancelled(cancel) || cancelledDuringBackfill) {
        meta.status = DataStatus::Partial;
        meta.error = "cancelled";
        if (!haveRows) {
            meta.status = DataStatus::Failed;
        } else {
            meta.lastSuccessfulAt = now;
        }
    } else if (!haveRows && !failedWindows.empty()) {
        meta.status = firstFailStatus;
        meta.error = firstFailError;
    } else if (failedWindows.empty() && backfillFailures.empty() && !backfillBudgetExceeded) {
        meta.status = haveRows ? DataStatus::Success : DataStatus::Empty;
        if (!haveRows && initialMissing.empty()) meta.notes += "; no candles returned for the requested range";
        meta.lastSuccessfulAt = now;
    } else {
        meta.status = DataStatus::Partial;
        if (!failedWindows.empty()) {
            meta.error = firstFailError;
        } else if (!backfillFailures.empty()) {
            meta.error = "archive backfill failed for " + backfillFailures.front();
        } else {
            meta.error = "archive backfill budget reached (" + std::to_string(options_.maxArchiveBackfillDates) + ")";
        }
        if (!haveRows) {
            meta.status = firstFailStatus == DataStatus::Failed && failedWindows.empty() ? DataStatus::Failed : firstFailStatus;
        }
        meta.lastSuccessfulAt = now;
    }
    return out;
}

// ---------------------------------------------------------------------------
// Financials / shareholding / derivatives
// ---------------------------------------------------------------------------

FinancialData StockDataEngine::fetchFinancialsInternal(const std::string& symbol, int maxXbrl,
                                                       const CancelToken& cancel) {
    return nse_->fetchFinancials(symbol, maxXbrl, cancel);
}

FinancialData StockDataEngine::fetchFinancials(const std::string& symbolRaw, const CancelToken& cancel) {
    return fetchFinancials(symbolRaw, StockDataRequest{}.financialsMaxXbrl, cancel);
}

FinancialData StockDataEngine::fetchFinancials(const std::string& symbolRaw, int maxXbrl, const CancelToken& cancel) {
    FinancialData data;
    const std::string symbol = normalizeSymbol(symbolRaw);
    if (!isValidSymbol(symbol)) {
        const std::string err = "invalid symbol: '" + symbolRaw + "'";
        markFailed(data.integratedMeta, err);
        markFailed(data.legacyMeta, err);
        markFailed(data.xbrlMeta, err);
        return data;
    }
    if (NSEProvider::isIndexSymbol(symbol)) {
        markIndexBundleUnavailable({&data.integratedMeta, &data.legacyMeta, &data.xbrlMeta}, symbol, "financial results");
        return data;
    }
    return fetchFinancialsInternal(symbol, maxXbrl, cancel);
}

ShareholdingData StockDataEngine::fetchShareholdingInternal(const std::string& symbol, int maxXbrl,
                                                            const std::string& bseScripCode, bool allowBse,
                                                            const CancelToken& cancel) {
    ShareholdingData data = nse_->fetchShareholding(symbol, maxXbrl, cancel);
    const std::string scrip = trim(bseScripCode);
    if (!allowBse || scrip.empty() || hasUsableData(data.meta.status)) {
        return data;
    }
    // NSE listing failed: optionally try BSE's verified shareholding route. BSE frequently
    // answers 403 in automated environments; that outcome is reported, never bypassed.
    BseShareholdingResult b = bse_->fetchShareholding(scrip, cancel);
    const std::string nseStatus = toString(data.meta.status);
    const std::string nseError = data.meta.error;
    if (!b.rows.empty()) {
        std::vector<ShareholdingReport> reports;
        for (const auto& row : b.rows) {
            ShareholdingReport rep;
            rep.periodEnd = isIsoDate(row.periodEnd) ? row.periodEnd : normalizeDate(row.periodEnd).value_or(row.periodEnd);
            rep.broadcastDate = row.broadcastTime;
            rep.companyName = row.companyName;
            rep.recordId = "BSE:" + (row.scripCode.empty() ? scrip : row.scripCode) + ":" + rep.periodEnd;
            reports.push_back(std::move(rep));
        }
        // BSE returns oldest-first; groupShareholdingReports only needs consistent input.
        nse::groupShareholdingReports(reports);
        std::stable_sort(reports.begin(), reports.end(), [](const ShareholdingReport& a, const ShareholdingReport& b) {
            if (a.periodEnd != b.periodEnd) return a.periodEnd > b.periodEnd;
            return a.recordId > b.recordId;
        });
        data.reports = std::move(reports);
        data.meta.status = DataStatus::Partial;
        data.meta.error = "NSE shareholding listing failed (" + nseStatus + (nseError.empty() ? "" : ": " + nseError) +
                          "); listing rows below are BSE fallback data";
        data.meta.notes = "BSE fallback (Corp_Shareholding_ng) supplied " + std::to_string(data.reports.size()) +
                          " quarterly row(s): period end, broadcast time and company name only; no category percentages "
                          "(not present in BSE table) and no XBRL download for fallback rows";
        data.meta.sourceUrl = b.meta.sourceUrl;
        data.meta.retrievedAt = b.meta.retrievedAt;
        data.meta.fromCache = b.meta.fromCache;
        data.meta.stale = b.meta.fromCache;
        data.meta.recordCount = data.reports.size();
        data.meta.dataAsOf = data.reports.empty() ? std::string() : data.reports.front().periodEnd;
        data.meta.lastSuccessfulAt = nowIso8601Utc();

        data.xbrlMeta = DatasetMeta{};
        data.xbrlMeta.status = DataStatus::Unavailable;
        data.xbrlMeta.error = "no SHP XBRL downloaded for BSE fallback rows";
        data.xbrlMeta.notes = "BSE attachment paths were not fetched (not verified)";
        data.xbrlMeta.retrievedAt = nowIso8601Utc();
        data.truncated = false;
        return data;
    }
    std::string note = "BSE fallback attempted for scrip " + scrip + ": " + toString(b.meta.status);
    if (!b.meta.error.empty()) note += " (" + b.meta.error + ")";
    data.meta.notes = data.meta.notes.empty() ? note : data.meta.notes + "; " + note;
    return data;
}

ShareholdingData StockDataEngine::fetchShareholding(const std::string& symbolRaw, const CancelToken& cancel) {
    return fetchShareholding(symbolRaw, StockDataRequest{}.shareholdingMaxXbrl, cancel);
}

ShareholdingData StockDataEngine::fetchShareholding(const std::string& symbolRaw, int shareholdingMaxXbrl,
                                                   const CancelToken& cancel) {
    ShareholdingData data;
    const std::string symbol = normalizeSymbol(symbolRaw);
    if (!isValidSymbol(symbol)) {
        const std::string err = "invalid symbol: '" + symbolRaw + "'";
        markFailed(data.meta, err);
        markFailed(data.xbrlMeta, err);
        return data;
    }
    if (NSEProvider::isIndexSymbol(symbol)) {
        markIndexBundleUnavailable({&data.meta, &data.xbrlMeta}, symbol, "shareholding pattern");
        return data;
    }
    return fetchShareholdingInternal(symbol, shareholdingMaxXbrl, "", false, cancel);
}

DerivativesData StockDataEngine::fetchDerivativesInternal(const std::string& symbol, const std::string& expiry,
                                                          bool isIndex, const CancelToken& cancel) {
    return nse_->fetchDerivatives(symbol, isIndex, expiry, cancel);
}

DerivativesData StockDataEngine::fetchDerivatives(const std::string& symbolRaw, const CancelToken& cancel) {
    return fetchDerivatives(symbolRaw, std::string(), cancel);
}

DerivativesData StockDataEngine::fetchDerivatives(const std::string& symbolRaw, const std::string& expiry,
                                                  const CancelToken& cancel) {
    DerivativesData d;
    const std::string symbol = normalizeSymbol(symbolRaw);
    d.symbol = symbol;
    if (!isValidSymbol(symbol)) {
        const std::string err = "invalid symbol: '" + symbolRaw + "'";
        markFailed(d.meta, err);
        markFailed(d.contractsMeta, err);
        markFailed(d.chainMeta, err);
        d.optionChain.meta = d.chainMeta;
        return d;
    }
    const bool isIndex = NSEProvider::isIndexSymbol(symbol);
    d = fetchDerivativesInternal(symbol, expiry, isIndex, cancel);
    d.symbol = symbol;
    d.optionChain.meta = d.chainMeta;
    return d;
}

DerivativeQuotes StockDataEngine::fetchDerivativeQuotes(const std::string& symbolRaw, const CancelToken& cancel) {
    DerivativeQuotes out;
    const std::string symbol = normalizeSymbol(symbolRaw);
    out.symbol = symbol;
    if (!isValidSymbol(symbol)) {
        markFailed(out.meta, "invalid symbol: '" + symbolRaw + "'");
        return out;
    }
    out.isIndex = NSEProvider::isIndexSymbol(symbol);
    return nse_->fetchDerivativeQuotes(symbol, out.isIndex, cancel);
}

DerivativeContracts StockDataEngine::fetchDerivativeContracts(const std::string& symbolRaw, const CancelToken& cancel) {
    DerivativeContracts out;
    const std::string symbol = normalizeSymbol(symbolRaw);
    out.symbol = symbol;
    if (!isValidSymbol(symbol)) {
        markFailed(out.meta, "invalid symbol: '" + symbolRaw + "'");
        return out;
    }
    return nse_->fetchDerivativeContracts(symbol, cancel);
}

OptionChain StockDataEngine::fetchOptionChain(const std::string& symbolRaw, const CancelToken& cancel) {
    return fetchOptionChain(symbolRaw, std::string(), cancel);
}

OptionChain StockDataEngine::fetchOptionChain(const std::string& symbolRaw, const std::string& expiry,
                                              const CancelToken& cancel) {
    OptionChain out;
    const std::string symbol = normalizeSymbol(symbolRaw);
    out.symbol = symbol;
    if (!isValidSymbol(symbol)) {
        markFailed(out.meta, "invalid symbol: '" + symbolRaw + "'");
        return out;
    }
    return nse_->fetchOptionChain(symbol, NSEProvider::isIndexSymbol(symbol), expiry, cancel);
}

// ---------------------------------------------------------------------------
// Corporate / governance
// ---------------------------------------------------------------------------

Announcements StockDataEngine::fetchAnnouncements(const std::string& symbolRaw, const CancelToken& cancel) {
    Announcements out;
    const std::string symbol = normalizeSymbol(symbolRaw);
    if (!isValidSymbol(symbol)) {
        markFailed(out.meta, "invalid symbol: '" + symbolRaw + "'");
        return out;
    }
    if (NSEProvider::isIndexSymbol(symbol)) {
        markIndexUnavailable(out.meta, symbol, "corporate announcements");
        return out;
    }
    return nse_->fetchAnnouncements(symbol, std::string(), std::string(), cancel);
}

CorporateActions StockDataEngine::fetchCorporateActions(const std::string& symbolRaw, const CancelToken& cancel) {
    CorporateActions out;
    const std::string symbol = normalizeSymbol(symbolRaw);
    if (!isValidSymbol(symbol)) {
        markFailed(out.meta, "invalid symbol: '" + symbolRaw + "'");
        return out;
    }
    if (NSEProvider::isIndexSymbol(symbol)) {
        markIndexUnavailable(out.meta, symbol, "corporate actions");
        return out;
    }
    return nse_->fetchCorporateActions(symbol, cancel);
}

BoardMeetings StockDataEngine::fetchBoardMeetings(const std::string& symbolRaw, const CancelToken& cancel) {
    BoardMeetings out;
    const std::string symbol = normalizeSymbol(symbolRaw);
    if (!isValidSymbol(symbol)) {
        markFailed(out.meta, "invalid symbol: '" + symbolRaw + "'");
        return out;
    }
    if (NSEProvider::isIndexSymbol(symbol)) {
        markIndexUnavailable(out.meta, symbol, "board meetings");
        return out;
    }
    return nse_->fetchBoardMeetings(symbol, cancel);
}

EventCalendar StockDataEngine::fetchEventCalendar(const std::string& symbolRaw, const CancelToken& cancel) {
    EventCalendar out;
    const std::string symbol = normalizeSymbol(symbolRaw);
    if (!isValidSymbol(symbol)) {
        markFailed(out.meta, "invalid symbol: '" + symbolRaw + "'");
        return out;
    }
    if (NSEProvider::isIndexSymbol(symbol)) {
        markIndexUnavailable(out.meta, symbol, "event calendar");
        return out;
    }
    return nse_->fetchEventCalendar(symbol, cancel);
}

AnnualReports StockDataEngine::fetchAnnualReports(const std::string& symbolRaw, const CancelToken& cancel) {
    AnnualReports out;
    const std::string symbol = normalizeSymbol(symbolRaw);
    if (!isValidSymbol(symbol)) {
        markFailed(out.meta, "invalid symbol: '" + symbolRaw + "'");
        return out;
    }
    if (NSEProvider::isIndexSymbol(symbol)) {
        markIndexUnavailable(out.meta, symbol, "annual reports");
        return out;
    }
    return nse_->fetchAnnualReports(symbol, cancel);
}

GovernanceData StockDataEngine::fetchGovernanceInternal(const std::string& symbol, const CancelToken& cancel) {
    GovernanceData g;
    g.creditRatings = nse_->fetchCreditRatings(symbol, std::string(), std::string(), cancel);
    g.insiderTrading = nse_->fetchInsiderTrading(symbol, cancel);
    g.pledgedData = nse_->fetchPledgedData(symbol, cancel);
    return g;
}

GovernanceData StockDataEngine::fetchGovernance(const std::string& symbolRaw, const CancelToken& cancel) {
    GovernanceData g;
    const std::string symbol = normalizeSymbol(symbolRaw);
    if (!isValidSymbol(symbol)) {
        const std::string err = "invalid symbol: '" + symbolRaw + "'";
        markFailed(g.creditRatings.meta, err);
        markFailed(g.insiderTrading.meta, err);
        markFailed(g.pledgedData.meta, err);
        return g;
    }
    if (NSEProvider::isIndexSymbol(symbol)) {
        markIndexBundleUnavailable({&g.creditRatings.meta, &g.insiderTrading.meta, &g.pledgedData.meta}, symbol,
                                   "governance disclosures");
        return g;
    }
    return fetchGovernanceInternal(symbol, cancel);
}

CreditRatings StockDataEngine::fetchCreditRatings(const std::string& symbolRaw, const CancelToken& cancel) {
    CreditRatings out;
    const std::string symbol = normalizeSymbol(symbolRaw);
    if (!isValidSymbol(symbol)) {
        markFailed(out.meta, "invalid symbol: '" + symbolRaw + "'");
        return out;
    }
    if (NSEProvider::isIndexSymbol(symbol)) {
        markIndexUnavailable(out.meta, symbol, "credit ratings");
        return out;
    }
    return nse_->fetchCreditRatings(symbol, std::string(), std::string(), cancel);
}

InsiderTrading StockDataEngine::fetchInsiderTrading(const std::string& symbolRaw, const CancelToken& cancel) {
    InsiderTrading out;
    const std::string symbol = normalizeSymbol(symbolRaw);
    if (!isValidSymbol(symbol)) {
        markFailed(out.meta, "invalid symbol: '" + symbolRaw + "'");
        return out;
    }
    if (NSEProvider::isIndexSymbol(symbol)) {
        markIndexUnavailable(out.meta, symbol, "insider trading");
        return out;
    }
    return nse_->fetchInsiderTrading(symbol, cancel);
}

PledgedData StockDataEngine::fetchPledgedData(const std::string& symbolRaw, const CancelToken& cancel) {
    PledgedData out;
    const std::string symbol = normalizeSymbol(symbolRaw);
    if (!isValidSymbol(symbol)) {
        markFailed(out.meta, "invalid symbol: '" + symbolRaw + "'");
        return out;
    }
    if (NSEProvider::isIndexSymbol(symbol)) {
        markIndexUnavailable(out.meta, symbol, "pledged shares");
        return out;
    }
    return nse_->fetchPledgedData(symbol, cancel);
}

// ---------------------------------------------------------------------------
// fetchStock orchestration
// ---------------------------------------------------------------------------

StockData StockDataEngine::fetchStock(const std::string& symbol, const CancelToken& cancel,
                                      const ProgressCallback& progress) {
    return fetchStock(StockDataRequest::forSymbol(symbol), cancel, progress);
}

StockData StockDataEngine::fetchStock(const StockDataRequest& request, const CancelToken& cancel,
                                      const ProgressCallback& progress) {
    StockData stock;
    stock.request = request;
    const std::string symbol = normalizeSymbol(request.symbol);
    stock.symbol = symbol;
    std::string exchange = toUpper(trim(request.exchange));
    if (exchange.empty()) exchange = "NSE";
    stock.exchange = exchange;
    stock.requestedAt = nowIso8601Utc();

    if (!isValidSymbol(symbol)) {
        failRequestedDatasets(stock, request, "invalid symbol: '" + request.symbol +
                                                  "' (allowed characters: letters, digits, '&', '_', '-')");
        stock.completedAt = nowIso8601Utc();
        return stock;
    }
    if (exchange != "NSE") {
        failRequestedDatasets(stock, request, "unsupported exchange '" + exchange + "': this engine acquires NSE data only");
        stock.completedAt = nowIso8601Utc();
        return stock;
    }

    const bool isIndex = NSEProvider::isIndexSymbol(symbol);
    const bool bseAllowed = options_.enableBseFallback && !isIndex && !trim(request.bseScripCode).empty();

    struct Stage {
        std::string name;
        std::function<void()> run;
        std::function<DataStatus()> status;
    };
    std::vector<Stage> stages;

    // 1. Quote
    if (request.includeQuote) {
        if (isIndex) {
            stages.push_back({"quote", [&stock, &symbol]() { markIndexUnavailable(stock.quote.meta, symbol, "equity quote"); },
                              [&stock]() { return stock.quote.meta.status; }});
        } else {
            stages.push_back({"quote",
                              [&]() { stock.quote = fetchQuoteInternal(symbol, request.series, request.bseScripCode, bseAllowed, cancel); },
                              [&stock]() { return stock.quote.meta.status; }});
        }
    }

    // 2. Intraday (opt-in)
    if (request.includeIntraday) {
        if (isIndex) {
            stages.push_back({"intraday", [&stock, &symbol]() { markIndexUnavailable(stock.intraday.meta, symbol, "intraday series"); },
                              [&stock]() { return stock.intraday.meta.status; }});
        } else {
            stages.push_back({"intraday", [&]() { stock.intraday = nse_->fetchIntraday(symbol, "EQ", cancel); },
                              [&stock]() { return stock.intraday.meta.status; }});
        }
    }

    // 3. Historical EOD prices
    if (request.includeHistoricalPrices) {
        if (isIndex) {
            stages.push_back({"historical",
                              [&stock, &symbol]() { markIndexUnavailable(stock.historical.meta, symbol, "historical prices"); },
                              [&stock]() { return stock.historical.meta.status; }});
        } else {
            stages.push_back({"historical",
                              [&]() {
                                  std::function<void(const std::string&)> windowProgress;
                                  if (progress) {
                                      windowProgress = [&](const std::string& message) {
                                          FetchProgress p;
                                          p.stage = "historical-window";
                                          p.message = message;
                                          progress(p);
                                      };
                                  }
                                  stock.historical = fetchHistoricalInternal(
                                      symbol, request.historyFrom, request.historyTo,
                                      request.archiveBackfill && options_.enableArchiveBackfill, cancel, windowProgress);
                              },
                              [&stock]() { return stock.historical.meta.status; }});
        }
    }

    // 4. Financial results + XBRL
    if (request.includeFinancials) {
        if (isIndex) {
            stages.push_back({"financials",
                              [&stock, &symbol]() {
                                  markIndexBundleUnavailable(
                                      {&stock.financials.integratedMeta, &stock.financials.legacyMeta,
                                       &stock.financials.xbrlMeta},
                                      symbol, "financial results");
                              },
                              [&stock]() { return stock.financials.integratedMeta.status; }});
        } else {
            stages.push_back({"financials", [&]() { stock.financials = fetchFinancialsInternal(symbol, request.financialsMaxXbrl, cancel); },
                              [&stock]() { return stock.financials.integratedMeta.status; }});
        }
    }

    // 5. Announcements
    if (request.includeAnnouncements) {
        if (isIndex) {
            stages.push_back({"announcements",
                              [&stock, &symbol]() { markIndexUnavailable(stock.announcements.meta, symbol, "corporate announcements"); },
                              [&stock]() { return stock.announcements.meta.status; }});
        } else {
            stages.push_back({"announcements",
                              [&]() { stock.announcements = nse_->fetchAnnouncements(symbol, request.announcementsFrom, request.announcementsTo, cancel); },
                              [&stock]() { return stock.announcements.meta.status; }});
        }
    }

    // 6. Shareholding pattern
    if (request.includeShareholding) {
        if (isIndex) {
            stages.push_back({"shareholding",
                              [&stock, &symbol]() {
                                  markIndexBundleUnavailable({&stock.shareholding.meta, &stock.shareholding.xbrlMeta}, symbol,
                                                             "shareholding pattern");
                              },
                              [&stock]() { return stock.shareholding.meta.status; }});
        } else {
            stages.push_back({"shareholding",
                              [&]() {
                                  stock.shareholding = fetchShareholdingInternal(symbol, request.shareholdingMaxXbrl,
                                                                                 request.bseScripCode, bseAllowed, cancel);
                              },
                              [&stock]() { return stock.shareholding.meta.status; }});
        }
    }

    // 7. Derivatives: opt-in for equities, always fetched for index symbols (the only applicable dataset)
    if (request.includeDerivatives || isIndex) {
        stages.push_back({"derivatives",
                          [&]() { stock.derivatives = fetchDerivativesInternal(symbol, request.derivativeExpiry, isIndex, cancel); },
                          [&stock]() { return stock.derivatives.meta.status; }});
    }

    // 8. Corporate actions bundle: actions, board meetings, event calendar, annual reports
    if (request.includeCorporateActions) {
        if (isIndex) {
            stages.push_back({"corporate",
                              [&stock, &symbol]() {
                                  markIndexBundleUnavailable(
                                      {&stock.corporateActions.meta, &stock.boardMeetings.meta, &stock.eventCalendar.meta,
                                       &stock.annualReports.meta},
                                      symbol, "corporate actions/disclosures");
                              },
                              [&stock]() { return stock.corporateActions.meta.status; }});
        } else {
            stages.push_back({"corporate",
                              [&]() {
                                  stock.corporateActions = nse_->fetchCorporateActions(symbol, cancel);
                                  stock.boardMeetings = nse_->fetchBoardMeetings(symbol, cancel);
                                  stock.eventCalendar = nse_->fetchEventCalendar(symbol, cancel);
                                  stock.annualReports = nse_->fetchAnnualReports(symbol, cancel);
                              },
                              [&stock]() { return stock.corporateActions.meta.status; }});
        }
    }

    // 9. Governance bundle: credit ratings, insider trading, pledged shares
    if (request.includeGovernance) {
        if (isIndex) {
            stages.push_back({"governance",
                              [&stock, &symbol]() {
                                  markIndexBundleUnavailable(
                                      {&stock.creditRatings.meta, &stock.insiderTrading.meta, &stock.pledgedData.meta}, symbol,
                                      "governance disclosures");
                              },
                              [&stock]() { return stock.creditRatings.meta.status; }});
        } else {
            stages.push_back({"governance",
                              [&]() {
                                  GovernanceData g = fetchGovernanceInternal(symbol, cancel);
                                  stock.creditRatings = std::move(g.creditRatings);
                                  stock.insiderTrading = std::move(g.insiderTrading);
                                  stock.pledgedData = std::move(g.pledgedData);
                              },
                              [&stock]() { return stock.creditRatings.meta.status; }});
        }
    }

    const int total = static_cast<int>(stages.size());
    std::atomic<int> completed{0};
    std::mutex progressMutex;
    auto emit = [&](const FetchProgress& p) {
        if (!progress) return;
        std::lock_guard<std::mutex> lock(progressMutex);
        try {
            progress(p);
        } catch (...) {
        }
    };

    auto runStage = [&](const Stage& stage) {
        emit(FetchProgress{stage.name, "started", completed.load(), total, std::string(), std::string()});
        bool threw = false;
        std::string exceptionText;
        try {
            stage.run();
        } catch (const std::exception& e) {
            threw = true;
            exceptionText = e.what();
        } catch (...) {
            threw = true;
            exceptionText = "unknown exception";
        }
        if (threw) markStageException(stock, stage.name, exceptionText);
        const int done = completed.fetch_add(1) + 1;
        const DataStatus status = stage.status ? stage.status() : DataStatus::Failed;
        emit(FetchProgress{stage.name, threw ? "exception" : "finished", done, total, stage.name, toString(status)});
    };

    const int workerCount = std::min<int>(options_.maxConcurrentDatasets, total);
    if (workerCount <= 1) {
        for (const auto& stage : stages) runStage(stage);
    } else {
        std::atomic<std::size_t> next{0};
        auto worker = [&]() {
            for (;;) {
                const std::size_t index = next.fetch_add(1);
                if (index >= stages.size()) break;
                runStage(stages[index]);
            }
        };
        std::vector<std::thread> threads;
        threads.reserve(static_cast<std::size_t>(workerCount));
        for (int i = 0; i < workerCount; ++i) threads.emplace_back(worker);
        for (auto& t : threads) t.join();
    }

    stock.cancelled = isCancelled(cancel);
    stock.completedAt = nowIso8601Utc();
    return stock;
}

}  // namespace stockdata
