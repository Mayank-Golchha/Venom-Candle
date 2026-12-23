#pragma once

#include <map>
#include <string>
#include <vector>

#include "stockdata/HttpClient.h"

namespace stockdata {

struct BseShareholdingRow {
    std::string scripCode;
    std::string companyName;
    std::string industry;
    std::string quarterLabel;    ///< sQtrName e.g. "September 2026"
    std::string broadcastTime;   ///< raw
    std::string periodEnd;       ///< EndDate raw ISO datetime prefix
    std::string xbrlAttachment;  ///< relative attachment path reported by BSE
};

struct BseShareholdingResult {
    DatasetMeta meta;
    std::vector<BseShareholdingRow> rows;
};

struct BseResultLine {
    std::string title;
    std::string v1;
    std::string v2;
    std::string v3;
};

struct BseResultsResult {
    DatasetMeta meta;
    std::string headers[4];          ///< col1..col4 labels ("(in Cr.)", "Sep-26", ...)
    std::vector<BseResultLine> resultInCr;
    std::vector<BseResultLine> resultInM;
    std::string rawBody;
};

struct BseAnnouncementRow {
    std::string newsId;
    std::string scripCode;
    std::string subject;
    std::string dateTime;      ///< DT_TM raw
    std::string newsDate;      ///< NEWS_DT raw
    std::string criticalNews;
    std::string announcementType;
    std::string headline;      ///< HEADLINE / MORE if present
};

struct BseAnnouncementsResult {
    DatasetMeta meta;
    std::vector<BseAnnouncementRow> rows;
    long totalRowCount = -1;
    std::string rawBody;
};

/// Optional BSE secondary provider. BSE's API is undocumented and was observed to answer 403
/// to most automated requests from this environment even with browser headers, so the engine
/// does not call it by default. It never bypasses access controls: 401/403 become
/// DataStatus::AccessRestricted.
class BSEProvider {
public:
    explicit BSEProvider(HttpClient& http, std::string apiBase = "https://api.bseindia.com");

    BseShareholdingResult fetchShareholding(const std::string& scripCode, const CancelToken& cancel = nullptr);
    BseResultsResult fetchResults(const std::string& scripCode, const CancelToken& cancel = nullptr);
    BseAnnouncementsResult fetchAnnouncements(const std::string& scripCode, const std::string& fromYyyymmdd,
                                              const std::string& toYyyymmdd, int page = 1,
                                              const CancelToken& cancel = nullptr);

    /// Scrip codes confirmed during research (used only when a caller asks for BSE explicitly).
    static const std::map<std::string, std::string>& knownScripCodes();

    const std::string& apiBase() const { return apiBase_; }

private:
    HttpResponse get(const std::string& url, long cacheTtlSeconds, const CancelToken& cancel);

    HttpClient& http_;
    std::string apiBase_;
};

}  // namespace stockdata
