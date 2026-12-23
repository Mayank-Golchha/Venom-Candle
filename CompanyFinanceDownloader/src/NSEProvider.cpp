#include "stockdata/NSEProvider.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <set>

#include "stockdata/NSEParsers.h"
#include "stockdata/Util.h"
#include "stockdata/ZipReader.h"

namespace stockdata {

namespace {

constexpr long kTtlQuote = 30;
constexpr long kTtlIntraday = 60;
constexpr long kTtlAnnouncements = 600;
constexpr long kTtlStatic = 3600;
constexpr long kTtlListings = 1800;
constexpr long kTtlXbrl = 86400;
constexpr long kTtlArchive = 7 * 86400;
constexpr long kTtlMeta = 86400;

void beginFetch(DatasetMeta& meta, const std::string& url) {
    meta = DatasetMeta{};
    meta.sourceUrl = url;
    meta.retrievedAt = nowIso8601Utc();
}

void markHttpMeta(DatasetMeta& meta, const HttpResponse& resp) {
    meta.fromCache = resp.fromCache;
    meta.stale = resp.fromCache;
}

void markSuccess(DatasetMeta& meta) {
    meta.lastSuccessfulAt = nowIso8601Utc();
}

DataStatus statusForHttp(const HttpResponse& resp) {
    if (resp.cancelled) return DataStatus::Failed;
    if (!resp.transportOk) return DataStatus::Failed;
    if (resp.statusCode == 429) return DataStatus::RateLimited;
    if (resp.statusCode == 401 || resp.statusCode == 403) return DataStatus::AccessRestricted;
    if (resp.statusCode == 404 || resp.statusCode == 410) return DataStatus::Unavailable;
    return DataStatus::Failed;
}

/// Maps a non-2xx/cancelled response onto meta. Returns true when the response was a failure.
bool applyHttpFailure(DatasetMeta& meta, const HttpResponse& resp) {
    meta.status = statusForHttp(resp);
    if (resp.cancelled) {
        meta.error = "cancelled";
    } else if (!resp.transportOk) {
        meta.error = resp.error.empty() ? "transport error" : resp.error;
    } else if (resp.statusCode == 429) {
        meta.error = "HTTP 429 rate limited (Retry-After honours attempted)";
    } else if (resp.statusCode == 401 || resp.statusCode == 403) {
        meta.error = "HTTP " + std::to_string(resp.statusCode) + " access restricted (not bypassed)";
    } else if (resp.statusCode == 404 || resp.statusCode == 410) {
        meta.error = "HTTP " + std::to_string(resp.statusCode) + " not available at source";
    } else {
        meta.error = "HTTP " + std::to_string(resp.statusCode);
    }
    return true;
}

HttpResponse httpGet(HttpClient& http, const std::string& url, long ttl, const CancelToken& cancel,
                     const std::string& accept = "application/json, text/plain, */*") {
    HttpRequest req;
    req.url = url;
    req.accept = accept;
    // NSE's API front door expects a same-site browser Referer in addition to the UA/Accept.
    req.referer = "https://www.nseindia.in/";
    req.cacheTtlSeconds = ttl;
    return http.execute(req, cancel);
}

template <typename T, typename Parser>
T fetchSimple(HttpClient& http, const std::string& url, long ttl, const CancelToken& cancel, Parser parser) {
    T out;
    beginFetch(out.meta, url);
    const HttpResponse resp = httpGet(http, url, ttl, cancel);
    markHttpMeta(out.meta, resp);
    if (!resp.httpOk()) {
        applyHttpFailure(out.meta, resp);
        return out;
    }
    if (!parser(resp.body, out.meta, out.items)) return out;
    if (out.meta.status == DataStatus::Success || out.meta.status == DataStatus::Partial ||
        out.meta.status == DataStatus::Empty) {
        markSuccess(out.meta);
    }
    return out;
}

std::string monthShort(int m) {
    static const char* names[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    if (m < 1 || m > 12) return "Jan";
    return names[m - 1];
}

/// Converts ISO or DD-MMM-YYYY into NSE's expiry display form "22-Dec-2026".
std::string formatNseExpiry(const std::string& raw) {
    auto iso = normalizeDate(raw);
    if (!iso) return trim(raw);
    const int y = std::stoi(iso->substr(0, 4));
    const int m = std::stoi(iso->substr(5, 2));
    const int d = std::stoi(iso->substr(8, 2));
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%02d-%s-%04d", d, monthShort(m).c_str(), y);
    return std::string(buf);
}

struct AttachmentStats {
    std::size_t downloaded = 0;
    std::size_t failed = 0;
    std::size_t restricted = 0;
    std::size_t rateLimited = 0;
    std::size_t unavailable = 0;
    std::size_t otherFailed = 0;
    bool allCached = true;
    bool anyCached = false;
    std::string latestPeriodEnd;
    std::string firstError;
};

void finalizeAttachmentMeta(DatasetMeta& meta, const std::string& firstUrl, const std::string& label,
                            std::size_t candidates, int maxItems, bool truncated, bool cancelled,
                            const AttachmentStats& st) {
    meta.sourceUrl = firstUrl;
    meta.retrievedAt = nowIso8601Utc();
    meta.recordCount = st.downloaded;
    meta.fromCache = st.downloaded > 0 && st.anyCached && st.allCached;
    meta.stale = meta.fromCache;
    meta.dataAsOf = st.latestPeriodEnd;

    std::string notes = "parsed " + std::to_string(st.downloaded) + " of " + std::to_string(candidates) +
                        " available " + label;
    if (st.failed > 0) notes += "; " + std::to_string(st.failed) + " failed";
    if (maxItems >= 0 && truncated) notes += " (limit " + std::to_string(maxItems) + " reached)";
    if (cancelled) notes += "; cancelled before completion";
    meta.notes = notes;

    if (st.downloaded > 0) {
        meta.lastSuccessfulAt = nowIso8601Utc();
        if (st.failed == 0 && !truncated && !cancelled) {
            meta.status = DataStatus::Success;
        } else {
            meta.status = DataStatus::Partial;
            if (!st.firstError.empty()) meta.error = st.firstError;
        }
        return;
    }
    if (cancelled) {
        meta.status = DataStatus::Failed;
        meta.error = "cancelled";
        return;
    }
    if (st.restricted > 0) {
        meta.status = DataStatus::AccessRestricted;
        meta.error = st.firstError.empty() ? "access restricted while downloading " + label : st.firstError;
    } else if (st.rateLimited > 0) {
        meta.status = DataStatus::RateLimited;
        meta.error = st.firstError.empty() ? "rate limited while downloading " + label : st.firstError;
    } else if (candidates == 0) {
        meta.status = DataStatus::Unavailable;
        meta.error = "no " + label + " available";
    } else if (st.unavailable > 0 && st.otherFailed == 0) {
        meta.status = DataStatus::Unavailable;
        meta.error = st.firstError.empty() ? label + " not available at source" : st.firstError;
    } else {
        meta.status = DataStatus::Failed;
        meta.error = st.firstError.empty() ? ("failed to download " + label) : st.firstError;
    }
}

void recordParseFailure(AttachmentStats& st, const std::string& context) {
    ++st.failed;
    ++st.otherFailed;
    if (st.firstError.empty()) st.firstError = context;
}

bool jsonBoolCompat(const json& j, const char* key, bool def = false) {
    if (!j.is_object()) return def;
    auto it = j.find(key);
    if (it == j.end() || it->is_null()) return def;
    if (it->is_boolean()) return it->get<bool>();
    if (it->is_string()) {
        const std::string v = toLower(trim(it->get<std::string>()));
        if (v == "true" || v == "y" || v == "yes" || v == "1") return true;
        if (v == "false" || v == "n" || v == "no" || v == "0") return false;
    }
    if (it->is_number()) return it->get<double>() != 0.0;
    return def;
}

std::string baseNameOf(const std::string& url) {
    std::string u = url;
    while (!u.empty() && (u.back() == '/' || u.back() == ' ')) u.pop_back();
    const auto slash = u.find_last_of('/');
    return slash == std::string::npos ? u : u.substr(slash + 1);
}

void recordAttachmentFailure(AttachmentStats& st, const HttpResponse& resp, const std::string& context) {
    ++st.failed;
    if (resp.statusCode == 401 || resp.statusCode == 403) ++st.restricted;
    else if (resp.statusCode == 429) ++st.rateLimited;
    else if (resp.statusCode == 404 || resp.statusCode == 410) ++st.unavailable;
    else ++st.otherFailed;
    if (st.firstError.empty()) {
        if (resp.cancelled) st.firstError = "cancelled";
        else if (!resp.transportOk) st.firstError = context + ": " + (resp.error.empty() ? "transport error" : resp.error);
        else st.firstError = context + ": HTTP " + std::to_string(resp.statusCode);
    }
}

}  // namespace

NSEProvider::NSEProvider(HttpClient& http, std::string webBase, std::string archiveBase)
    : http_(http), webBase_(std::move(webBase)), archiveBase_(std::move(archiveBase)) {
    while (!webBase_.empty() && webBase_.back() == '/') webBase_.pop_back();
    while (!archiveBase_.empty() && archiveBase_.back() == '/') archiveBase_.pop_back();
}

HttpResponse NSEProvider::get(const std::string& url, long cacheTtlSeconds, const CancelToken& cancel,
                              const std::string& accept) {
    return httpGet(http_, url, cacheTtlSeconds, cancel, accept);
}

bool NSEProvider::isIndexSymbol(const std::string& symbol) {
    static const std::set<std::string> kIndices = {"NIFTY",      "BANKNIFTY", "FINNIFTY", "MIDCPNIFTY",
                                                   "NIFTYNXT50", "INDIAVIX",  "NIFTYIT",  "NIFTY50"};
    return kIndices.count(toUpper(trim(symbol))) > 0;
}

// ---------------------------------------------------------------------------
// Quote / metadata / intraday
// ---------------------------------------------------------------------------

NSEProvider::SymbolMeta NSEProvider::fetchSymbolMeta(const std::string& symbol, const CancelToken& cancel) {
    SymbolMeta out;
    const std::string url = webBase_ +
                            "/api/NextApi/apiClient/GetQuoteApi?functionName=getMetaData&symbol=" + urlEncode(symbol);
    beginFetch(out.meta, url);
    const HttpResponse resp = get(url, kTtlMeta, cancel);
    markHttpMeta(out.meta, resp);
    if (!resp.httpOk()) {
        applyHttpFailure(out.meta, resp);
        return out;
    }
    json j;
    std::string perr;
    if (!parseJson(resp.body, j, perr) || !j.is_object()) {
        out.meta.status = DataStatus::Failed;
        out.meta.error = perr.empty() ? "metadata payload is not a JSON object" : perr;
        return out;
    }
    out.isin = jsonString(j, "isin");
    out.companyName = jsonString(j, "companyName");
    out.isFno = jsonBoolCompat(j, "isFNOSec");
    out.isIndex = jsonBoolCompat(j, "isIndex");
    out.ok = !out.isin.empty() || !out.companyName.empty();
    out.meta.status = out.ok ? DataStatus::Success : DataStatus::Empty;
    out.meta.recordCount = out.ok ? 1 : 0;
    out.meta.dataAsOf = out.meta.retrievedAt;
    if (out.ok) markSuccess(out.meta);
    return out;
}

QuoteSnapshot NSEProvider::fetchQuote(const std::string& symbol, const std::string& series, const CancelToken& cancel) {
    QuoteSnapshot q;
    q.symbol = symbol;
    q.series = series;
    const std::string url = webBase_ + "/api/NextApi/apiClient/GetQuoteApi?functionName=getSymbolData&marketType=N&series=" +
                            urlEncode(series) + "&symbol=" + urlEncode(symbol);
    beginFetch(q.meta, url);
    const HttpResponse resp = get(url, kTtlQuote, cancel);
    markHttpMeta(q.meta, resp);
    if (!resp.httpOk()) {
        applyHttpFailure(q.meta, resp);
        return q;
    }
    if (!nse::parseQuote(resp.body, q.meta, q)) return q;
    markSuccess(q.meta);
    if (q.symbol.empty()) q.symbol = symbol;
    if (q.series.empty()) q.series = series;
    return q;
}

IntradaySeries NSEProvider::fetchIntraday(const std::string& symbol, const std::string& series, const CancelToken& cancel) {
    IntradaySeries out;
    const std::string identifier = toUpper(symbol) + (series.empty() ? "EQ" : toUpper(series)) + "N";
    const std::string primary = webBase_ + "/api/NextApi/apiClient/marketWatchApi?functionName=getSymbolgraphData&identifier=" +
                                urlEncode(identifier) + "&flag=1D";
    beginFetch(out.meta, primary);
    HttpResponse resp = get(primary, kTtlIntraday, cancel);
    markHttpMeta(out.meta, resp);
    if (!resp.httpOk()) {
        applyHttpFailure(out.meta, resp);
        if (resp.cancelled) return out;
        // Fallback endpoint (verified live) when the primary chart route fails.
        const std::string fallback = webBase_ + "/api/chart-databyindex-dynamic?index=" + urlEncode(identifier) + "&type=symbol";
        DatasetMeta fm;
        beginFetch(fm, fallback);
        const HttpResponse fresp = get(fallback, kTtlIntraday, cancel);
        markHttpMeta(fm, fresp);
        if (!fresp.httpOk() || !nse::parseIntraday(fresp.body, fm, out)) {
            out.meta.sourceUrl = fallback;
            out.meta.retrievedAt = fm.retrievedAt;
            out.meta.notes = "primary chart endpoint failed (" + out.meta.error + "); fallback failed too";
            if (!fresp.httpOk()) applyHttpFailure(out.meta, fresp);
            return out;
        }
        out.meta = fm;
        out.meta.notes = "served by fallback /api/chart-databyindex-dynamic after primary failure";
        out.identifier = identifier;
        markSuccess(out.meta);
        return out;
    }
    if (!nse::parseIntraday(resp.body, out.meta, out)) return out;
    if (out.identifier.empty()) out.identifier = identifier;
    markSuccess(out.meta);
    return out;
}

// ---------------------------------------------------------------------------
// Historical prices + archive
// ---------------------------------------------------------------------------

HistoricalWindowResult NSEProvider::fetchHistoricalWindow(const std::string& symbol, const std::string& /*series*/,
                                                          const std::string& fromIso, const std::string& toIso,
                                                          const CancelToken& cancel) {
    HistoricalWindowResult w;
    const std::string url = webBase_ + "/api/historicalOR/generateSecurityWiseHistoricalData?from=" + toNseDate(fromIso) +
                            "&to=" + toNseDate(toIso) + "&symbol=" + urlEncode(symbol) +
                            "&type=priceVolumeDeliverable&series=ALL";
    beginFetch(w.meta, url);
    const HttpResponse resp = get(url, kTtlStatic, cancel);
    markHttpMeta(w.meta, resp);
    if (!resp.httpOk()) {
        applyHttpFailure(w.meta, resp);
        w.requestFailed = true;
        return w;
    }
    w.candles = nse::parseHistoricalApi(resp.body, w.meta);
    if (w.meta.status == DataStatus::Failed) {
        w.requestFailed = true;
        return w;
    }
    if (w.meta.status == DataStatus::Success || w.meta.status == DataStatus::Partial) markSuccess(w.meta);
    if (!w.candles.empty()) w.meta.dataAsOf = w.candles.back().date;
    return w;
}

BhavcopyResult NSEProvider::fetchBhavcopy(const std::string& dateIso, const std::string& symbol, const CancelToken& cancel) {
    BhavcopyResult r;
    const bool udiff = dateIso >= "2024-07-08";
    std::string url;
    if (udiff) {
        url = archiveBase_ + "/content/cm/BhavCopy_NSE_CM_0_0_0_" + compactDate(dateIso) + "_F_0000.csv.zip";
    } else {
        auto e = epochDay(dateIso);
        if (!e) {
            r.meta.status = DataStatus::Failed;
            r.meta.error = "invalid date for bhavcopy: " + dateIso;
            return r;
        }
        const int y = std::stoi(dateIso.substr(0, 4));
        const int m = std::stoi(dateIso.substr(5, 2));
        url = archiveBase_ + "/content/historical/EQUITIES/" + std::to_string(y) + "/" + monthAbbrUpper(m) + "/" +
              legacyBhavFileName(dateIso);
    }
    beginFetch(r.meta, url);
    const HttpResponse resp = get(url, kTtlArchive, cancel, "*/*");
    markHttpMeta(r.meta, resp);
    if (!resp.httpOk()) {
        applyHttpFailure(r.meta, resp);
        if (resp.statusCode == 404 || resp.statusCode == 410) r.noFileForDate = true;
        return r;
    }
    std::string memberName, csv, zerr;
    if (!ZipReader::extractFirstFile(resp.body, memberName, csv, zerr)) {
        r.meta.status = DataStatus::Failed;
        r.meta.error = "bhavcopy zip error: " + zerr;
        return r;
    }
    const nse::BhavcopyParseResult parsed = nse::parseBhavcopyCsv(csv, udiff, symbol, dateIso);
    if (!parsed.headerOk) {
        r.meta.status = DataStatus::Failed;
        r.meta.error = "bhavcopy CSV error: " + parsed.error;
        return r;
    }
    r.meta.notes = "archive member " + memberName;
    if (parsed.rows.empty()) {
        r.meta.status = DataStatus::Empty;
        r.meta.recordCount = 0;
        r.meta.notes += "; symbol not present in bhavcopy for " + dateIso;
        markSuccess(r.meta);
        return r;
    }
    const DailyCandle* pick = &parsed.rows.front();
    for (const auto& c : parsed.rows) {
        if (toUpper(c.series) == "EQ") {
            pick = &c;
            break;
        }
    }
    r.candle = *pick;
    r.found = true;
    r.meta.status = DataStatus::Success;
    r.meta.recordCount = 1;
    r.meta.dataAsOf = r.candle.date;
    markSuccess(r.meta);
    return r;
}

// ---------------------------------------------------------------------------
// Financial results + XBRL
// ---------------------------------------------------------------------------

FinancialData NSEProvider::fetchFinancials(const std::string& symbol, int maxXbrl, const CancelToken& cancel) {
    FinancialData data;
    const std::string now = nowIso8601Utc();

    // ---- 1. Integrated filings listing (paged) -----------------------------
    {
        DatasetMeta& im = data.integratedMeta;
        std::string firstUrl;
        std::vector<FinancialStatement> rows;
        int totalCount = -1;
        int collected = 0;
        bool anyOk = false;
        bool allCached = true;
        bool anyCached = false;
        bool complete = true;
        DataStatus failStatus = DataStatus::Failed;
        std::string failError;
        int page = 1;
        for (; page <= 50; ++page) {
            const std::string url = webBase_ +
                                    "/api/integrated-filing-results?index=equities&type=Integrated%20Filing-%20Financials&symbol=" +
                                    urlEncode(symbol) + "&page=" + std::to_string(page) + "&size=20";
            if (page == 1) {
                firstUrl = url;
                beginFetch(im, url);
            }
            const HttpResponse resp = get(url, kTtlListings, cancel);
            if (page == 1) markHttpMeta(im, resp);
            allCached = allCached && resp.fromCache;
            anyCached = anyCached || resp.fromCache;
            if (!resp.httpOk()) {
                complete = false;
                if (resp.cancelled) {
                    failStatus = DataStatus::Failed;
                    failError = "cancelled";
                } else {
                    DatasetMeta tmp;
                    applyHttpFailure(tmp, resp);
                    failStatus = tmp.status;
                    failError = tmp.error;
                }
                if (page > 1) failError = "page " + std::to_string(page) + ": " + failError;
                break;
            }
            std::vector<FinancialStatement> pageRows;
            DatasetMeta pm;
            int tc = 0, rp = 0, ps = 0;
            if (!nse::parseIntegratedFilingsPage(resp.body, page, pm, pageRows, tc, rp, ps)) {
                complete = false;
                failStatus = pm.status;
                failError = "page " + std::to_string(page) + ": " + pm.error;
                break;
            }
            anyOk = true;
            rows.insert(rows.end(), pageRows.begin(), pageRows.end());
            collected += static_cast<int>(pageRows.size());
            totalCount = tc;
            if (pageRows.empty()) break;
            if (totalCount > 0 && collected >= totalCount) break;
            if (ps > 0 && static_cast<int>(pageRows.size()) < ps && collected < totalCount) break;
        }
        if (page > 50 && totalCount > collected) {
            complete = false;
            failStatus = DataStatus::Partial;
            failError = "pagination safety limit (50 pages) reached";
        }
        im.sourceUrl = firstUrl;
        im.retrievedAt = now;
        im.recordCount = rows.size();
        im.fromCache = anyCached && allCached;
        im.stale = im.fromCache;
        if (anyOk && complete) {
            im.status = rows.empty() ? DataStatus::Empty : DataStatus::Success;
            im.lastSuccessfulAt = now;
        } else if (anyOk) {
            im.status = DataStatus::Partial;
            im.error = failError.empty() ? "listing incomplete" : failError;
            im.lastSuccessfulAt = now;
            im.notes = "partial listing: " + std::to_string(rows.size()) + " rows fetched" +
                       (totalCount >= 0 ? " of ~" + std::to_string(totalCount) : "");
        } else {
            im.status = failStatus;
            im.error = failError.empty() ? "integrated filings listing failed" : failError;
        }
        data.filings.insert(data.filings.end(), rows.begin(), rows.end());
    }

    // ---- 2. Legacy listings (Quarterly + Annual) ---------------------------
    {
        DatasetMeta& lm = data.legacyMeta;
        std::vector<FinancialStatement> rows;
        std::string firstUrl;
        std::string notes;
        bool anyOk = false;
        bool anyCached = false;
        bool allCached = true;
        bool anyFailed = false;
        DataStatus firstFail = DataStatus::Failed;
        std::string firstErr;
        int okCount = 0;
        for (const char* period : {"Quarterly", "Annual"}) {
            const std::string url = webBase_ + "/api/corporates-financial-results?index=equities&period=" + period +
                                    "&symbol=" + urlEncode(symbol);
            if (firstUrl.empty()) firstUrl = url;
            const HttpResponse resp = get(url, kTtlListings, cancel);
            anyCached = anyCached || resp.fromCache;
            allCached = allCached && resp.fromCache;
            if (!resp.httpOk()) {
                anyFailed = true;
                if (firstErr.empty()) {
                    DatasetMeta tmp;
                    applyHttpFailure(tmp, resp);
                    firstFail = tmp.status;
                    firstErr = std::string(period) + " listing: " + tmp.error;
                }
                continue;
            }
            std::vector<FinancialStatement> pageRows;
            DatasetMeta pm;
            if (!nse::parseLegacyResults(resp.body, period, pm, pageRows)) {
                anyFailed = true;
                if (firstErr.empty()) {
                    firstFail = pm.status;
                    firstErr = std::string(period) + " listing: " + pm.error;
                }
                continue;
            }
            anyOk = true;
            ++okCount;
            rows.insert(rows.end(), pageRows.begin(), pageRows.end());
            notes += std::string(period) + ": " + std::to_string(pageRows.size()) + " rows; ";
            if (rows.empty() && pm.status == DataStatus::Empty) notes += "(" + std::string(period) + " empty) ";
        }
        beginFetch(lm, firstUrl);
        lm.retrievedAt = now;
        lm.recordCount = rows.size();
        lm.fromCache = anyCached && allCached && okCount > 0;
        lm.stale = lm.fromCache;
        lm.notes = trim(notes);
        if (anyOk && !anyFailed) {
            lm.status = rows.empty() ? DataStatus::Empty : DataStatus::Success;
            lm.lastSuccessfulAt = now;
        } else if (anyOk) {
            lm.status = DataStatus::Partial;
            lm.error = firstErr;
            lm.lastSuccessfulAt = now;
        } else {
            lm.status = firstFail;
            lm.error = firstErr.empty() ? "legacy results listing failed" : firstErr;
        }
        data.filings.insert(data.filings.end(), rows.begin(), rows.end());
    }

    // ---- 3. Merge, dedupe across sources and mark canonical filings --------
    nse::mergeAndDedupeFilings(data);

    // ---- 4. XBRL attachments ----------------------------------------------
    std::vector<std::size_t> candidates;
    for (std::size_t i = 0; i < data.filings.size(); ++i) {
        if (data.filings[i].xbrlAvailable && !data.filings[i].xbrlUrl.empty()) candidates.push_back(i);
    }
    std::stable_sort(candidates.begin(), candidates.end(), [&](std::size_t a, std::size_t b) {
        const auto& x = data.filings[a];
        const auto& y = data.filings[b];
        if (x.periodEnd != y.periodEnd) return x.periodEnd > y.periodEnd;
        if (x.canonicalForPeriod != y.canonicalForPeriod) return x.canonicalForPeriod;
        if (x.basis != y.basis) return x.basis < y.basis;
        return x.seqId > y.seqId;
    });
    const std::size_t limit =
        maxXbrl < 0 ? candidates.size() : std::min<std::size_t>(candidates.size(), static_cast<std::size_t>(maxXbrl));
    data.truncated = limit < candidates.size();
    {
        DatasetMeta& xm = data.xbrlMeta;
        if (limit == 0 && candidates.empty()) {
            xm.retrievedAt = now;
            xm.status = DataStatus::Unavailable;
            xm.error = "no XBRL attachments available for these filings";
            xm.notes = "listed filings carry no usable XBRL URL";
        } else if (limit == 0) {
            xm.retrievedAt = now;
            xm.status = DataStatus::Unavailable;
            xm.error = "XBRL download disabled by financialsMaxXbrl=0";
            xm.notes = std::to_string(candidates.size()) + " XBRL instances available but not downloaded";
        } else {
            AttachmentStats st;
            std::string firstUrl;
            bool cancelled = false;
            for (std::size_t k = 0; k < limit; ++k) {
                if (isCancelled(cancel)) {
                    cancelled = true;
                    break;
                }
                FinancialStatement& stmt = data.filings[candidates[k]];
                if (firstUrl.empty()) firstUrl = stmt.xbrlUrl;
                const HttpResponse resp = get(stmt.xbrlUrl, kTtlXbrl, cancel, "application/xml, text/xml, */*");
                st.allCached = st.allCached && resp.fromCache;
                st.anyCached = st.anyCached || resp.fromCache;
                if (isCancelled(cancel) || resp.cancelled) {
                    cancelled = true;
                    break;
                }
                if (!resp.httpOk()) {
                    recordAttachmentFailure(st, resp, "XBRL " + baseNameOf(stmt.xbrlUrl));
                    stmt.parseNote = "download failed: " + (st.firstError.empty() ? "HTTP error" : st.firstError);
                    continue;
                }
                stmt.xbrlFetched = true;
                DatasetMeta tmp;
                beginFetch(tmp, stmt.xbrlUrl);
                tmp.fromCache = resp.fromCache;
                tmp.stale = resp.fromCache;
                if (nse::parseXbrlInstance(resp.body, tmp, stmt)) {
                    ++st.downloaded;
                    if (stmt.periodEnd > st.latestPeriodEnd) st.latestPeriodEnd = stmt.periodEnd;
                } else {
                    recordParseFailure(st, "XBRL parse failed for " + baseNameOf(stmt.xbrlUrl) + ": " + tmp.error);
                    stmt.parseNote = "parse failed: " + tmp.error;
                }
            }
            data.xbrlDownloaded = st.downloaded;
            data.xbrlFailed = st.failed;
            finalizeAttachmentMeta(xm, firstUrl, "XBRL instance(s)", candidates.size(), maxXbrl, data.truncated,
                                   cancelled, st);
        }
    }
    return data;
}

// ---------------------------------------------------------------------------
// Shareholding
// ---------------------------------------------------------------------------

ShareholdingData NSEProvider::fetchShareholding(const std::string& symbol, int maxXbrl, const CancelToken& cancel) {
    ShareholdingData data;
    const std::string now = nowIso8601Utc();
    const std::string url = webBase_ + "/api/corporate-share-holdings-master?index=equities&symbol=" + urlEncode(symbol);
    beginFetch(data.meta, url);
    const HttpResponse resp = get(url, kTtlListings, cancel);
    markHttpMeta(data.meta, resp);
    if (!resp.httpOk()) {
        applyHttpFailure(data.meta, resp);
        data.xbrlMeta.status = DataStatus::NotRequested;
        return data;
    }
    if (!nse::parseShareholdingList(resp.body, data.meta, data.reports)) {
        data.xbrlMeta.status = DataStatus::NotRequested;
        return data;
    }
    nse::groupShareholdingReports(data.reports);
    markSuccess(data.meta);
    if (data.reports.empty()) {
        data.xbrlMeta.status = DataStatus::Unavailable;
        data.xbrlMeta.error = "no shareholding reports listed";
        return data;
    }

    std::vector<std::size_t> candidates;
    for (std::size_t i = 0; i < data.reports.size(); ++i) {
        if (!data.reports[i].xbrlUrl.empty()) candidates.push_back(i);
    }
    std::stable_sort(candidates.begin(), candidates.end(), [&](std::size_t a, std::size_t b) {
        const auto& x = data.reports[a];
        const auto& y = data.reports[b];
        if (x.periodEnd != y.periodEnd) return x.periodEnd > y.periodEnd;
        if (x.latestForPeriod != y.latestForPeriod) return x.latestForPeriod;
        return x.recordId > y.recordId;
    });
    // Several listing rows (e.g. original + revised entries) can point at the same XBRL file;
    // download and parse each unique instance once, keeping the highest-priority listing row.
    {
        std::vector<std::size_t> unique;
        std::set<std::string> seenUrls;
        for (std::size_t idx : candidates) {
            if (seenUrls.insert(data.reports[idx].xbrlUrl).second) unique.push_back(idx);
        }
        candidates.swap(unique);
    }
    const std::size_t limit =
        maxXbrl < 0 ? candidates.size() : std::min<std::size_t>(candidates.size(), static_cast<std::size_t>(maxXbrl));
    data.truncated = limit < candidates.size();

    DatasetMeta& xm = data.xbrlMeta;
    if (limit == 0) {
        xm.retrievedAt = now;
        xm.status = DataStatus::Unavailable;
        xm.error = candidates.empty() ? "no shareholding XBRL links available"
                                      : "shareholding XBRL download disabled by shareholdingMaxXbrl=0";
        xm.notes = std::to_string(candidates.size()) + " SHP XBRL instance(s) listed";
        return data;
    }
    AttachmentStats st;
    std::string firstUrl;
    bool cancelled = false;
    for (std::size_t k = 0; k < limit; ++k) {
        if (isCancelled(cancel)) {
            cancelled = true;
            break;
        }
        ShareholdingReport& rep = data.reports[candidates[k]];
        if (firstUrl.empty()) firstUrl = rep.xbrlUrl;
        const HttpResponse xresp = get(rep.xbrlUrl, kTtlXbrl, cancel, "application/xml, text/xml, */*");
        st.allCached = st.allCached && xresp.fromCache;
        st.anyCached = st.anyCached || xresp.fromCache;
        if (isCancelled(cancel) || xresp.cancelled) {
            cancelled = true;
            break;
        }
        if (!xresp.httpOk()) {
            recordAttachmentFailure(st, xresp, "SHP XBRL " + baseNameOf(rep.xbrlUrl));
            rep.parseNote = "download failed: " + (st.firstError.empty() ? "HTTP error" : st.firstError);
            continue;
        }
        rep.xbrlFetched = true;
        DatasetMeta tmp;
        beginFetch(tmp, rep.xbrlUrl);
        tmp.fromCache = xresp.fromCache;
        tmp.stale = xresp.fromCache;
        if (nse::parseShareholdingXbrl(xresp.body, tmp, rep)) {
            ++st.downloaded;
            if (rep.periodEnd > st.latestPeriodEnd) st.latestPeriodEnd = rep.periodEnd;
        } else {
            recordParseFailure(st, "SHP XBRL parse failed for " + baseNameOf(rep.xbrlUrl) + ": " + tmp.error);
            rep.parseNote = "parse failed: " + tmp.error;
        }
    }
    data.xbrlDownloaded = st.downloaded;
    data.xbrlFailed = st.failed;
    finalizeAttachmentMeta(xm, firstUrl, "SHP XBRL instance(s)", candidates.size(), maxXbrl, data.truncated, cancelled, st);
    return data;
}

// ---------------------------------------------------------------------------
// Derivatives
// ---------------------------------------------------------------------------

DerivativeQuotes NSEProvider::fetchDerivativeQuotes(const std::string& symbol, bool isIndex, const CancelToken& cancel) {
    DerivativeQuotes d;
    d.symbol = symbol;
    d.isIndex = isIndex;
    const std::string url = webBase_ + "/api/NextApi/apiClient/GetQuoteApi?functionName=getSymbolDerivativesData&symbol=" +
                            urlEncode(symbol);
    beginFetch(d.meta, url);
    const HttpResponse resp = get(url, kTtlQuote, cancel);
    markHttpMeta(d.meta, resp);
    if (!resp.httpOk()) {
        applyHttpFailure(d.meta, resp);
    } else if (nse::parseDerivativeQuotes(resp.body, d.meta, d.quotes, d.quotesTimestamp)) {
        if (d.quotes.empty()) {
            // No active F&O contracts is a valid answer (the underlying is simply not in F&O).
            d.meta.notes = "no active F&O contracts returned for this underlying";
            d.meta.status = DataStatus::Success;
        }
        markSuccess(d.meta);
    }
    return d;
}

DerivativeContracts NSEProvider::fetchDerivativeContracts(const std::string& symbol, const CancelToken& cancel) {
    DerivativeContracts d;
    d.symbol = symbol;
    const std::string url = webBase_ + "/api/option-chain-contract-info?symbol=" + urlEncode(symbol);
    beginFetch(d.meta, url);
    const HttpResponse resp = get(url, kTtlStatic, cancel);
    markHttpMeta(d.meta, resp);
    if (!resp.httpOk()) {
        applyHttpFailure(d.meta, resp);
    } else if (nse::parseContractInfo(resp.body, d.meta, d.expiryDates, d.strikePrices)) {
        markSuccess(d.meta);
    }
    return d;
}

OptionChain NSEProvider::fetchOptionChainResolved(const std::string& symbol, bool isIndex,
                                                  const std::string& expiryRequested, const std::string& nearestExpiry,
                                                  const CancelToken& cancel) {
    OptionChain out;
    out.symbol = symbol;
    DatasetMeta chainMeta;
    std::string expiry = trim(expiryRequested);
    if (expiry.empty() && !nearestExpiry.empty()) expiry = nearestExpiry;
    if (isCancelled(cancel)) {
        chainMeta.retrievedAt = nowIso8601Utc();
        chainMeta.status = DataStatus::Failed;
        chainMeta.error = "cancelled";
        out.meta = chainMeta;
        return out;
    }
    if (expiry.empty()) {
        chainMeta.retrievedAt = nowIso8601Utc();
        chainMeta.status = DataStatus::Unavailable;
        chainMeta.error = "no expiry date available (contract info unavailable and no expiry requested)";
        out.meta = chainMeta;
        return out;
    }
    const std::string nseExpiry = formatNseExpiry(expiry);
    const std::string kind = isIndex ? "Indices" : "Equity";
    const std::string url = webBase_ + "/api/option-chain-v3?type=" + urlEncode(kind) + "&symbol=" + urlEncode(symbol) +
                            "&expiry=" + urlEncode(nseExpiry);
    beginFetch(chainMeta, url);
    const HttpResponse resp = get(url, kTtlQuote, cancel);
    markHttpMeta(chainMeta, resp);
    if (!resp.httpOk()) {
        applyHttpFailure(chainMeta, resp);
    } else if (nse::parseOptionChain(resp.body, symbol, kind, nseExpiry, chainMeta, out)) {
        markSuccess(chainMeta);
    }
    // OptionChain::meta mirrors the authoritative chainMeta carried by DerivativesData.
    out.meta = chainMeta;
    return out;
}

OptionChain NSEProvider::fetchOptionChain(const std::string& symbol, bool isIndex, const std::string& expiryRequested,
                                          const CancelToken& cancel) {
    std::string nearestExpiry;
    if (trim(expiryRequested).empty() && !isCancelled(cancel)) {
        const DerivativeContracts contracts = fetchDerivativeContracts(symbol, cancel);
        if (!contracts.expiryDates.empty()) nearestExpiry = contracts.expiryDates.front();
    }
    return fetchOptionChainResolved(symbol, isIndex, expiryRequested, nearestExpiry, cancel);
}

DerivativesData NSEProvider::fetchDerivatives(const std::string& symbol, bool isIndex, const std::string& expiryRequested,
                                              const CancelToken& cancel) {
    DerivativesData d;
    d.symbol = symbol;
    d.isIndex = isIndex;

    // 1. Active F&O contract quotes.
    DerivativeQuotes quotes = fetchDerivativeQuotes(symbol, isIndex, cancel);
    d.meta = quotes.meta;
    d.quotesTimestamp = std::move(quotes.quotesTimestamp);
    d.quotes = std::move(quotes.quotes);

    // 2. Expiry dates + strikes.
    DerivativeContracts contracts = fetchDerivativeContracts(symbol, cancel);
    d.contractsMeta = contracts.meta;
    d.expiryDates = std::move(contracts.expiryDates);
    d.strikePrices = std::move(contracts.strikePrices);

    // 3. Option chain for the nearest expiry (or the requested one).
    d.optionChainRequested = true;
    const std::string nearestExpiry = d.expiryDates.empty() ? std::string() : d.expiryDates.front();
    OptionChain chain = fetchOptionChainResolved(symbol, isIndex, expiryRequested, nearestExpiry, cancel);
    d.chainMeta = chain.meta;
    d.optionChain = std::move(chain);
    d.optionChain.meta = d.chainMeta;
    return d;
}

// ---------------------------------------------------------------------------
// Announcements and other corporate datasets
// ---------------------------------------------------------------------------

Announcements NSEProvider::fetchAnnouncements(const std::string& symbol, const std::string& fromRaw, const std::string& toRaw,
                                              const CancelToken& cancel) {
    Announcements out;
    std::string url = webBase_ + "/api/corporate-announcements?index=equities&symbol=" + urlEncode(symbol);
    auto paramDate = [](const std::string& raw) -> std::string {
        if (trim(raw).empty()) return std::string();
        auto iso = normalizeDate(raw);
        return iso ? toNseDate(*iso) : trim(raw);
    };
    const std::string from = paramDate(fromRaw);
    const std::string to = paramDate(toRaw);
    if (!from.empty()) {
        url += "&from_date=" + urlEncode(from);
        out.dateFiltered = true;
    }
    if (!to.empty()) {
        url += "&to_date=" + urlEncode(to);
        out.dateFiltered = true;
    }
    beginFetch(out.meta, url);
    const HttpResponse resp = get(url, kTtlAnnouncements, cancel);
    markHttpMeta(out.meta, resp);
    if (!resp.httpOk()) {
        applyHttpFailure(out.meta, resp);
        return out;
    }
    if (!nse::parseAnnouncements(resp.body, out.meta, out.items)) return out;
    markSuccess(out.meta);
    return out;
}

CorporateActions NSEProvider::fetchCorporateActions(const std::string& symbol, const CancelToken& cancel) {
    const std::string url = webBase_ + "/api/corporates-corporateActions?index=equities&symbol=" + urlEncode(symbol);
    return fetchSimple<CorporateActions>(http_, url, kTtlStatic, cancel, nse::parseCorporateActions);
}

BoardMeetings NSEProvider::fetchBoardMeetings(const std::string& symbol, const CancelToken& cancel) {
    const std::string url = webBase_ + "/api/corporate-board-meetings?index=equities&symbol=" + urlEncode(symbol);
    return fetchSimple<BoardMeetings>(http_, url, kTtlStatic, cancel, nse::parseBoardMeetings);
}

EventCalendar NSEProvider::fetchEventCalendar(const std::string& symbol, const CancelToken& cancel) {
    const std::string url = webBase_ + "/api/event-calendar?index=equities&symbol=" + urlEncode(symbol);
    return fetchSimple<EventCalendar>(http_, url, kTtlStatic, cancel, nse::parseEventCalendar);
}

AnnualReports NSEProvider::fetchAnnualReports(const std::string& symbol, const CancelToken& cancel) {
    const std::string url = webBase_ + "/api/annual-reports?index=equities&symbol=" + urlEncode(symbol);
    return fetchSimple<AnnualReports>(http_, url, kTtlStatic, cancel, nse::parseAnnualReports);
}

InsiderTrading NSEProvider::fetchInsiderTrading(const std::string& symbol, const CancelToken& cancel) {
    const std::string url = webBase_ + "/api/corporates-pit?index=equities&symbol=" + urlEncode(symbol);
    return fetchSimple<InsiderTrading>(http_, url, kTtlListings, cancel, nse::parseInsiderTrades);
}

PledgedData NSEProvider::fetchPledgedData(const std::string& symbol, const CancelToken& cancel) {
    const std::string url = webBase_ + "/api/corporate-pledgedata?index=equities&symbol=" + urlEncode(symbol);
    return fetchSimple<PledgedData>(http_, url, kTtlListings, cancel, nse::parsePledges);
}

CreditRatings NSEProvider::fetchCreditRatings(const std::string& symbol, const std::string& isin,
                                              const std::string& companyName, const CancelToken& cancel) {
    CreditRatings out;
    const std::string url = webBase_ + "/api/corporate-credit-rating?index=equities&symbol=" + urlEncode(symbol);
    beginFetch(out.meta, url);
    const HttpResponse resp = get(url, kTtlListings, cancel);
    markHttpMeta(out.meta, resp);
    if (!resp.httpOk()) {
        applyHttpFailure(out.meta, resp);
        return out;
    }
    std::vector<CreditRating> all;
    if (!nse::parseCreditRatings(resp.body, out.meta, all)) return out;

    std::string idIsin = trim(isin);
    std::string idName = trim(companyName);
    if (idIsin.empty() && idName.empty()) {
        const SymbolMeta symbolMeta = fetchSymbolMeta(symbol, cancel);
        if (symbolMeta.ok) {
            idIsin = symbolMeta.isin;
            if (idName.empty()) idName = symbolMeta.companyName;
        } else if (!symbolMeta.meta.error.empty()) {
            out.meta.error = symbolMeta.meta.error;
        }
    }
    if (idIsin.empty() && idName.empty()) {
        // Cannot attribute global rows to this company reliably; keep them but say so.
        out.items = std::move(all);
        out.clientSideFiltered = false;
        out.meta.recordCount = out.items.size();
        out.meta.status = out.items.empty() ? DataStatus::Empty : DataStatus::Partial;
        out.meta.notes = "company identity unavailable; rows are the unfiltered global credit-rating feed";
        out.meta.lastSuccessfulAt = nowIso8601Utc();
        return out;
    }
    const std::string wantIsin = toUpper(idIsin);
    const std::string wantName = toUpper(idName);
    const std::string wantSymbol = toUpper(trim(symbol));
    for (auto& c : all) {
        const bool isinHit = !wantIsin.empty() && toUpper(c.isin) == wantIsin;
        const bool nameHit = !wantName.empty() && toUpper(trim(c.companyName)) == wantName;
        const bool symbolHit = !c.symbol.empty() && toUpper(c.symbol) == wantSymbol;
        if (isinHit || nameHit || symbolHit) {
            c.symbolMatched = true;
            out.items.push_back(std::move(c));
        }
    }
    out.clientSideFiltered = true;
    out.meta.recordCount = out.items.size();
    out.meta.status = out.items.empty() ? DataStatus::Empty : DataStatus::Success;
    out.meta.notes = "source returned " + std::to_string(all.size()) + " credit-rating rows across companies (route is not symbol-filtered); " +
                     std::to_string(out.items.size()) + " matched ISIN/company name/symbol";
    out.meta.dataAsOf = out.items.empty() ? std::string() : out.items.front().broadcastAt;
    out.meta.lastSuccessfulAt = nowIso8601Utc();
    return out;
}

}  // namespace stockdata
