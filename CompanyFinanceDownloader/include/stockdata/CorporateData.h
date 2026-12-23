#pragma once

#include <optional>
#include <string>
#include <vector>

#include "stockdata/DataStatus.h"

namespace stockdata {

// ---------------------------------------------------------------------------
// Corporate announcements
// ---------------------------------------------------------------------------

struct Announcement {
    std::string seqId;          ///< unique NSE id (dedupe key)
    std::string symbol;
    std::string companyName;
    std::string isin;
    std::string category;       ///< desc / subject
    std::string headline;       ///< attchmntText or desc
    std::string description;    ///< attchmntText (full text)
    std::string attachmentUrl;
    std::string attachmentSize;
    std::string broadcastAt;    ///< an_dt (raw)
    std::string disseminatedAt; ///< exchdisstime (raw)
    std::string timestampRaw;   ///< dt (raw)
    std::string industry;
    std::string xbrlUrl;        ///< when source provides one
    std::optional<bool> hasXbrl;
};

struct Announcements {
    DatasetMeta meta;
    std::vector<Announcement> items;
    bool dateFiltered = false;
};

// ---------------------------------------------------------------------------
// Corporate actions
// ---------------------------------------------------------------------------

struct CorporateAction {
    std::string symbol;
    std::string companyName;
    std::string series;
    std::string isin;
    std::string subject;
    std::string exDate;          ///< ISO when parseable, else raw; empty when "-"
    std::string recordDate;
    std::string bookClosureStart;
    std::string bookClosureEnd;
    std::string ndStartDate;
    std::string ndEndDate;
    std::string faceValue;       ///< raw string as reported
    std::string broadcastAt;     ///< caBroadcastDate raw
};

struct CorporateActions {
    DatasetMeta meta;
    std::vector<CorporateAction> items;
};

// ---------------------------------------------------------------------------
// Board meetings / event calendar / annual reports (corporate disclosures)
// ---------------------------------------------------------------------------

struct BoardMeeting {
    std::string symbol;
    std::string companyName;
    std::string isin;
    std::string meetingDate;  ///< ISO or raw
    std::string purpose;
    std::string description;
    std::string broadcastAt;
    std::string attachmentUrl;
    std::string meetingType;
    std::string originalMeetingDate;  ///< source typo "oriiginalMeetingDate" preserved
    std::string proposedMeetingDate;
};

struct BoardMeetings {
    DatasetMeta meta;
    std::vector<BoardMeeting> items;
};

struct EventCalendarEntry {
    std::string symbol;
    std::string company;
    std::string purpose;
    std::string description;
    std::string date;  ///< ISO or raw
};

struct EventCalendar {
    DatasetMeta meta;
    std::vector<EventCalendarEntry> items;
};

struct AnnualReport {
    std::string companyName;
    std::string fromYear;
    std::string toYear;
    std::string submissionType;
    std::string broadcastAt;
    std::string disseminatedAt;
    std::string fileName;      ///< PDF URL
    std::string attachmentSize;
};

struct AnnualReports {
    DatasetMeta meta;
    std::vector<AnnualReport> items;
};

// ---------------------------------------------------------------------------
// Governance: credit ratings, insider trading (PIT), pledged shares
// ---------------------------------------------------------------------------

struct CreditRating {
    std::string appId;
    std::string symbol;       ///< may be empty at source
    std::string companyName;
    std::string isin;
    std::string subject;
    std::string agency;
    std::string rating;
    std::string ratingAction;
    std::string outlook;
    std::string ratingDateRaw;    ///< DateofCR raw "DD-MM-YYYY"
    std::string reportingDate;
    std::string broadcastAt;
    std::string earlierAvailable; ///< EarlierCRAvailable raw
    std::string earlierAgency;
    std::string earlierRating;
    std::string earlierRatingAction;
    std::string earlierOutlook;
    bool symbolMatched = false;   ///< true when returned by a symbol-scoped query
};

struct CreditRatings {
    DatasetMeta meta;
    std::vector<CreditRating> items;
    bool clientSideFiltered = false;  ///< source returned other companies too; filtered by ISIN/name
};

struct InsiderTrade {
    std::string did;
    std::string pid;
    std::string symbol;
    std::string company;
    std::string acquirerName;
    std::string personCategory;
    std::string acquisitionMode;
    std::string transactionType;
    std::string securityType;
    std::optional<double> buyQuantity;
    std::optional<double> buyValue;
    std::optional<double> sellQuantity;
    std::optional<double> sellValue;
    std::optional<double> securitiesAcquired;
    std::optional<double> beforeShares;
    std::optional<double> beforePercent;
    std::optional<double> afterShares;
    std::optional<double> afterPercent;
    std::string fromDate;   ///< acqfromDt raw
    std::string toDate;     ///< acqtoDt raw
    std::string intimationDate;
    std::string date;       ///< disclosure timestamp raw
    std::string xbrlUrl;
};

struct InsiderTrading {
    DatasetMeta meta;
    std::vector<InsiderTrade> items;
};

struct PledgeRecord {
    std::string companyName;
    std::string periodEnd;  ///< shp raw "30-Sep-2026"
    std::string broadcastAt;
    std::optional<double> promoterHoldingPercent;
    std::optional<double> promoterSharesPledgedPercent;
    std::optional<double> sharesPledged;
    std::optional<double> promoterHoldingShares;
    std::optional<double> publicHoldingShares;
    std::optional<double> totalIssuedShares;
    std::optional<double> totalDematShares;
    std::optional<double> nbfcPromoterShares;
    std::optional<double> nbfcNonPromoterShares;
};

struct PledgedData {
    DatasetMeta meta;
    std::vector<PledgeRecord> items;
};

}  // namespace stockdata
