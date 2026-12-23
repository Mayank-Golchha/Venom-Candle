#include "stockdata/BSEProvider.h"

#include <map>
#include <set>

#include "stockdata/Util.h"

namespace stockdata {

namespace {

/// BSE's API rejects some requests based on header shape; these mirror a browser same-site
/// fetch from www.bseindia.com (no cookies, no bypass attempts).
void applyBseBrowserHeaders(HttpRequest& req) {
    req.referer = "https://www.bseindia.com/";
    req.accept = "application/json, text/plain, */*";
    req.headers["Accept-Language"] = "en-US,en;q=0.9";
    req.headers["Origin"] = "https://www.bseindia.com";
    req.headers["Sec-Fetch-Site"] = "same-site";
    req.headers["Sec-Fetch-Mode"] = "cors";
    req.headers["Sec-Fetch-Dest"] = "empty";
}

void beginBse(DatasetMeta& meta, const std::string& url) {
    meta = DatasetMeta{};
    meta.sourceUrl = url;
    meta.retrievedAt = nowIso8601Utc();
}

void applyBseHttpFailure(DatasetMeta& meta, const HttpResponse& resp) {
    meta.fromCache = resp.fromCache;
    meta.stale = resp.fromCache;
    if (resp.cancelled) {
        meta.status = DataStatus::Failed;
        meta.error = "cancelled";
    } else if (!resp.transportOk) {
        meta.status = DataStatus::Failed;
        meta.error = resp.error.empty() ? "transport error" : resp.error;
    } else if (resp.statusCode == 429) {
        meta.status = DataStatus::RateLimited;
        meta.error = "HTTP 429 rate limited";
    } else if (resp.statusCode == 401 || resp.statusCode == 403) {
        meta.status = DataStatus::AccessRestricted;
        meta.error = "HTTP " + std::to_string(resp.statusCode) + " access restricted (not bypassed)";
    } else if (resp.statusCode == 404 || resp.statusCode == 410) {
        meta.status = DataStatus::Unavailable;
        meta.error = "HTTP " + std::to_string(resp.statusCode) + " not available at source";
    } else {
        meta.status = DataStatus::Failed;
        meta.error = "HTTP " + std::to_string(resp.statusCode);
    }
}

/// Some BSE endpoints return a JSON document inside a JSON string.
bool parseBseJson(const std::string& body, json& out) {
    std::string err;
    if (!parseJson(body, out, err)) return false;
    if (out.is_string()) {
        json inner;
        if (!parseJson(out.get<std::string>(), inner, err)) return false;
        out = std::move(inner);
    }
    return true;
}

}  // namespace

BSEProvider::BSEProvider(HttpClient& http, std::string apiBase) : http_(http), apiBase_(std::move(apiBase)) {
    while (!apiBase_.empty() && apiBase_.back() == '/') apiBase_.pop_back();
}

const std::map<std::string, std::string>& BSEProvider::knownScripCodes() {
    static const std::map<std::string, std::string> codes = {
        {"HDFCBANK", "500180"}, {"RELIANCE", "500325"}, {"TCS", "532540"}, {"INFY", "500209"},
    };
    return codes;
}

HttpResponse BSEProvider::get(const std::string& url, long cacheTtlSeconds, const CancelToken& cancel) {
    HttpRequest req;
    req.url = url;
    req.cacheTtlSeconds = cacheTtlSeconds;
    req.useCache = false;  // BSE responses were observed to vary; keep them uncached by default
    (void)cacheTtlSeconds;
    applyBseBrowserHeaders(req);
    return http_.execute(req, cancel);
}

BseShareholdingResult BSEProvider::fetchShareholding(const std::string& scripCode, const CancelToken& cancel) {
    BseShareholdingResult out;
    const std::string url =
        apiBase_ + "/BseIndiaAPI/api/Corp_Shareholding_ng/w?scripcode=" + urlEncode(scripCode) + "&flag=0&indtype=";
    beginBse(out.meta, url);
    const HttpResponse resp = get(url, 1800, cancel);
    if (!resp.httpOk()) {
        applyBseHttpFailure(out.meta, resp);
        return out;
    }
    out.meta.fromCache = resp.fromCache;
    out.meta.stale = resp.fromCache;
    json j;
    if (!parseBseJson(resp.body, j) || !j.is_object() || !j.contains("Table") || !j["Table"].is_array()) {
        out.meta.status = DataStatus::Failed;
        out.meta.error = "BSE shareholding payload is not a JSON object with a Table array";
        return out;
    }
    for (const json& r : j["Table"]) {
        if (!r.is_object()) continue;
        BseShareholdingRow row;
        row.scripCode = jsonString(r, "FLD_ScripCode");
        row.companyName = jsonString(r, "Company_NAme");
        row.industry = jsonString(r, "industry_name");
        row.quarterLabel = jsonString(r, "sQtrName");
        row.broadcastTime = jsonString(r, "broadcastTime");
        row.periodEnd = jsonString(r, "EndDate");
        if (row.periodEnd.size() > 10) row.periodEnd = row.periodEnd.substr(0, 10);
        row.xbrlAttachment = jsonString(r, "XBRLAttachment");
        out.rows.push_back(std::move(row));
    }
    out.meta.recordCount = out.rows.size();
    out.meta.dataAsOf = out.rows.empty() ? std::string() : out.rows.front().periodEnd;
    out.meta.status = out.rows.empty() ? DataStatus::Empty : DataStatus::Success;
    if (!out.rows.empty()) out.meta.lastSuccessfulAt = nowIso8601Utc();
    return out;
}

BseResultsResult BSEProvider::fetchResults(const std::string& scripCode, const CancelToken& cancel) {
    BseResultsResult out;
    const std::string url = apiBase_ + "/BseIndiaAPI/api/TabResults_PAR/w?scripcode=" + urlEncode(scripCode) + "&tabtype=RESULTS";
    beginBse(out.meta, url);
    const HttpResponse resp = get(url, 1800, cancel);
    if (!resp.httpOk()) {
        applyBseHttpFailure(out.meta, resp);
        return out;
    }
    out.meta.fromCache = resp.fromCache;
    out.meta.stale = resp.fromCache;
    out.rawBody = resp.body;
    json j;
    if (!parseBseJson(resp.body, j) || !j.is_object()) {
        out.meta.status = DataStatus::Failed;
        out.meta.error = "BSE results payload is not a JSON object";
        return out;
    }
    for (int i = 0; i < 4; ++i) out.headers[i] = jsonString(j, ("col" + std::to_string(i + 1)).c_str());
    auto readLines = [&j](const char* key) {
        std::vector<BseResultLine> lines;
        auto it = j.find(key);
        if (it == j.end() || !it->is_array()) return lines;
        for (const json& r : *it) {
            if (!r.is_object()) continue;
            BseResultLine line;
            line.title = jsonString(r, "title");
            line.v1 = jsonString(r, "v1");
            line.v2 = jsonString(r, "v2");
            line.v3 = jsonString(r, "v3");
            lines.push_back(std::move(line));
        }
        return lines;
    };
    out.resultInCr = readLines("resultinCr");
    out.resultInM = readLines("resultinM");
    out.meta.recordCount = out.resultInCr.size();
    out.meta.status = out.resultInCr.empty() && out.resultInM.empty() ? DataStatus::Empty : DataStatus::Success;
    if (out.meta.status == DataStatus::Success) out.meta.lastSuccessfulAt = nowIso8601Utc();
    return out;
}

BseAnnouncementsResult BSEProvider::fetchAnnouncements(const std::string& scripCode, const std::string& fromYyyymmdd,
                                                       const std::string& toYyyymmdd, int page,
                                                       const CancelToken& cancel) {
    BseAnnouncementsResult out;
    // Note: the probed category query used strSearch=P&strType=C; a scrip-scoped query is formed by
    // supplying strScrip. When strScrip is empty, results are company-category announcements.
    const std::string url = apiBase_ + "/BseIndiaAPI/api/AnnSubCategoryGetData/w?pageno=" + std::to_string(page) +
                            "&strCat=Result&strPrevDate=" + urlEncode(fromYyyymmdd) + "&strToDate=" + urlEncode(toYyyymmdd) +
                            "&strSearch=P&strScrip=" + urlEncode(scripCode) + "&strType=C&subcategory=-1";
    beginBse(out.meta, url);
    const HttpResponse resp = get(url, 600, cancel);
    if (!resp.httpOk()) {
        applyBseHttpFailure(out.meta, resp);
        return out;
    }
    out.meta.fromCache = resp.fromCache;
    out.meta.stale = resp.fromCache;
    out.rawBody = resp.body;
    json j;
    if (!parseBseJson(resp.body, j) || !j.is_object()) {
        out.meta.status = DataStatus::Failed;
        out.meta.error = "BSE announcements payload is not a JSON object";
        return out;
    }
    if (j.contains("Table") && j["Table"].is_array()) {
        for (const json& r : j["Table"]) {
            if (!r.is_object()) continue;
            BseAnnouncementRow row;
            row.newsId = jsonString(r, "NEWSID");
            row.scripCode = jsonString(r, "SCRIP_CD");
            row.subject = jsonString(r, "NEWSSUB");
            row.dateTime = jsonString(r, "DT_TM");
            row.newsDate = jsonString(r, "NEWS_DT");
            row.criticalNews = jsonString(r, "CRITICALNEWS");
            row.announcementType = jsonString(r, "ANNOUNCEMENT_TYPE");
            row.headline = jsonString(r, "HEADLINE");
            if (row.headline.empty()) row.headline = jsonString(r, "MORE");
            out.rows.push_back(std::move(row));
        }
    }
    if (j.contains("Table1") && j["Table1"].is_array() && !j["Table1"].empty()) {
        out.totalRowCount = static_cast<long>(jsonOptInt(j["Table1"][0], "ROWCNT").value_or(-1));
    }
    out.meta.recordCount = out.rows.size();
    out.meta.dataAsOf = out.rows.empty() ? std::string() : out.rows.front().newsDate;
    out.meta.status = out.rows.empty() ? DataStatus::Empty : DataStatus::Success;
    if (!out.rows.empty()) out.meta.lastSuccessfulAt = nowIso8601Utc();
    return out;
}

}  // namespace stockdata
