#include "stockdata/StockData.h"

#include <algorithm>

namespace stockdata {

const char* toString(DataStatus status) {
    switch (status) {
        case DataStatus::NotRequested:
            return "NotRequested";
        case DataStatus::Success:
            return "Success";
        case DataStatus::Partial:
            return "Partial";
        case DataStatus::Empty:
            return "Empty";
        case DataStatus::Unavailable:
            return "Unavailable";
        case DataStatus::Failed:
            return "Failed";
        case DataStatus::RateLimited:
            return "RateLimited";
        case DataStatus::AccessRestricted:
            return "AccessRestricted";
    }
    return "Unknown";
}

std::vector<const FinancialStatement*> canonicalFilings(const FinancialData& data) {
    std::vector<const FinancialStatement*> result;
    for (const auto& f : data.filings) {
        if (f.canonicalForPeriod) result.push_back(&f);
    }
    std::sort(result.begin(), result.end(), [](const FinancialStatement* a, const FinancialStatement* b) {
        if (a->periodEnd != b->periodEnd) return a->periodEnd > b->periodEnd;
        return a->basis < b->basis;  // Consolidated before Standalone
    });
    return result;
}

std::vector<DatasetSummary> StockData::datasetSummaries() const {
    std::vector<DatasetSummary> out;
    auto add = [&out](const char* name, const DatasetMeta& meta) { out.push_back(DatasetSummary{name, meta}); };

    add("quote", quote.meta);
    add("historical", historical.meta);
    add("intraday", intraday.meta);
    add("financials.integrated", financials.integratedMeta);
    add("financials.legacy", financials.legacyMeta);
    add("financials.xbrl", financials.xbrlMeta);
    add("announcements", announcements.meta);
    add("shareholding.list", shareholding.meta);
    add("shareholding.xbrl", shareholding.xbrlMeta);
    add("derivatives.quotes", derivatives.meta);
    add("derivatives.contracts", derivatives.contractsMeta);
    add("derivatives.optionChain", derivatives.chainMeta);
    add("corporateActions", corporateActions.meta);
    add("boardMeetings", boardMeetings.meta);
    add("eventCalendar", eventCalendar.meta);
    add("annualReports", annualReports.meta);
    add("creditRatings", creditRatings.meta);
    add("insiderTrading", insiderTrading.meta);
    add("pledgedData", pledgedData.meta);
    return out;
}

bool StockData::hasAnyFailure() const {
    for (const auto& s : datasetSummaries()) {
        if (!s.meta.requested()) continue;
        switch (s.meta.status) {
            case DataStatus::Partial:
            case DataStatus::Failed:
            case DataStatus::RateLimited:
            case DataStatus::AccessRestricted:
                return true;
            default:
                break;
        }
    }
    return false;
}

bool StockData::hasPartial() const {
    for (const auto& s : datasetSummaries()) {
        if (s.meta.requested() && s.meta.status == DataStatus::Partial) return true;
    }
    return false;
}

}  // namespace stockdata
