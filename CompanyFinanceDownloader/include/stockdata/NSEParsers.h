#pragma once

#include <string>
#include <vector>

#include "stockdata/CorporateData.h"
#include "stockdata/DerivativesData.h"
#include "stockdata/FinancialData.h"
#include "stockdata/MarketData.h"
#include "stockdata/ShareholdingData.h"

/// Pure parsing helpers for NSE payloads. They never perform network I/O and never throw
/// for malformed input; on failure they set meta.status = Failed, meta.error and return false.
namespace stockdata::nse {

// --- market data -----------------------------------------------------------

bool parseQuote(const std::string& body, DatasetMeta& meta, QuoteSnapshot& out);
/// Parses historicalOR JSON. Sets meta.recordCount/status. Rows without a valid date are skipped
/// and counted in meta.notes (status Partial when some rows were skipped).
std::vector<DailyCandle> parseHistoricalApi(const std::string& body, DatasetMeta& meta);
struct BhavcopyParseResult {
    bool headerOk = false;
    std::string error;
    std::vector<DailyCandle> rows;  ///< rows for `symbol` (one per series typically)
};
/// Parses an EOD bhavcopy CSV (UDIFF if `udiff`, else legacy cm*.csv). Filters by symbol.
BhavcopyParseResult parseBhavcopyCsv(const std::string& csvText, bool udiff, const std::string& symbol,
                                     const std::string& fallbackIsoDate);
bool parseIntraday(const std::string& body, DatasetMeta& meta, IntradaySeries& out);

// --- corporate -------------------------------------------------------------

bool parseAnnouncements(const std::string& body, DatasetMeta& meta, std::vector<Announcement>& out);
bool parseCorporateActions(const std::string& body, DatasetMeta& meta, std::vector<CorporateAction>& out);
bool parseBoardMeetings(const std::string& body, DatasetMeta& meta, std::vector<BoardMeeting>& out);
bool parseEventCalendar(const std::string& body, DatasetMeta& meta, std::vector<EventCalendarEntry>& out);
bool parseAnnualReports(const std::string& body, DatasetMeta& meta, std::vector<AnnualReport>& out);
bool parseCreditRatings(const std::string& body, DatasetMeta& meta, std::vector<CreditRating>& out);
bool parseInsiderTrades(const std::string& body, DatasetMeta& meta, std::vector<InsiderTrade>& out);
bool parsePledges(const std::string& body, DatasetMeta& meta, std::vector<PledgeRecord>& out);

// --- financial results -----------------------------------------------------

/// Parses one page of integrated-filing-results. Appends normalized filings to `out`.
bool parseIntegratedFilingsPage(const std::string& body, int requestedPage, DatasetMeta& meta,
                                std::vector<FinancialStatement>& out, int& totalCount, int& responsePage,
                                int& pageSize);
bool parseLegacyResults(const std::string& body, const std::string& period, DatasetMeta& meta,
                        std::vector<FinancialStatement>& out);
/// Deduplicates listing rows across sources and marks the canonical (latest) filing for each
/// (periodEnd, basis); earlier originals/revised versions get `supersededBy`.
void mergeAndDedupeFilings(FinancialData& data);
/// Parses an XBRL instance into `stmt` (facts + headline figures). `meta` only used for errors/notes.
bool parseXbrlInstance(const std::string& xml, DatasetMeta& meta, FinancialStatement& stmt);

// --- shareholding ----------------------------------------------------------

bool parseShareholdingList(const std::string& body, DatasetMeta& meta, std::vector<ShareholdingReport>& out);
/// Marks the canonical row per period (revised/latest wins) via latestForPeriod/supersededByRecordId.
void groupShareholdingReports(std::vector<ShareholdingReport>& reports);
bool parseShareholdingXbrl(const std::string& xml, DatasetMeta& meta, ShareholdingReport& report);

// --- derivatives -----------------------------------------------------------

bool parseContractInfo(const std::string& body, DatasetMeta& meta, std::vector<std::string>& expiryDates,
                       std::vector<double>& strikePrices);
bool parseOptionChain(const std::string& body, const std::string& symbol, const std::string& instrumentKind,
                      const std::string& expiryRequested, DatasetMeta& meta, OptionChain& out);
bool parseDerivativeQuotes(const std::string& body, DatasetMeta& meta, std::vector<FnoContractQuote>& out,
                           std::string& timestamp);

}  // namespace stockdata::nse
