#pragma once

#include <string>
#include <vector>

#include "stockdata/CorporateData.h"
#include "stockdata/DerivativesData.h"
#include "stockdata/FinancialData.h"
#include "stockdata/MarketData.h"
#include "stockdata/ShareholdingData.h"
#include "stockdata/StockDataRequest.h"

namespace stockdata {

/// Name + metadata of one dataset inside StockData, for status inspection.
struct DatasetSummary {
    std::string name;
    DatasetMeta meta;
};

/// Strongly typed result of a fetch. Every dataset carries its own DatasetMeta, so partial
/// acquisition is explicit: a failed category never erases successful ones.
struct StockData {
    std::string symbol;
    std::string exchange;
    StockDataRequest request;
    std::string requestedAt;  ///< ISO-8601 UTC
    std::string completedAt;  ///< ISO-8601 UTC
    bool cancelled = false;

    QuoteSnapshot quote;
    HistoricalPrices historical;
    IntradaySeries intraday;
    FinancialData financials;
    Announcements announcements;
    ShareholdingData shareholding;
    DerivativesData derivatives;
    CorporateActions corporateActions;
    BoardMeetings boardMeetings;
    EventCalendar eventCalendar;
    AnnualReports annualReports;
    CreditRatings creditRatings;
    InsiderTrading insiderTrading;
    PledgedData pledgedData;

    /// Every dataset in a stable order (name, status, source URL, counts, timestamps, error).
    std::vector<DatasetSummary> datasetSummaries() const;
    /// True if any requested dataset ended Failed / RateLimited / AccessRestricted or Partial.
    bool hasAnyFailure() const;
    /// True if any requested dataset ended Partial.
    bool hasPartial() const;
};

}  // namespace stockdata
