#pragma once

#include <optional>
#include <string>
#include <vector>

#include "stockdata/DataStatus.h"

namespace stockdata {

/// One quarterly shareholding report row from NSE's listing, enriched with category-level
/// figures parsed from the SHP XBRL instance when available.
struct ShareholdingCategory {
    std::string category;       ///< member local name, e.g. "MutualFundsOrUTI"
    std::string categoryLabel;  ///< member QName tail without "Member"
    std::optional<double> shares;       ///< NumberOfShares
    std::optional<double> percentage;   ///< ShareholdingAsAPercentageOfTotalNumberOfShares as reported (unitRef "pure"; a fraction: 0.0126 means 1.26%, not multiplied)
};

struct ShareholdingReport {
    std::string periodEnd;       ///< ISO from `date` (record date / quarter end)
    std::string broadcastDate;   ///< raw
    std::string submissionDate;  ///< raw
    std::string xbrlUrl;
    std::string recordId;
    std::string companyName;
    std::string isin;
    bool revised = false;          ///< revisedData == "Y" or revisedStatus indicates revision
    std::string revisedDate;       ///< raw
    std::string revisedRemark;
    std::string listingPromoterRaw;   ///< raw pr_and_prgrp string
    std::string listingPublicRaw;     ///< raw public_val string
    std::string listingEmployeeRaw;   ///< raw employeeTrusts string
    bool latestForPeriod = true;      ///< canonical row for this periodEnd (revised/latest wins)
    std::string supersededByRecordId; ///< recordId of the canonical row when this row is superseded

    bool xbrlFetched = false;
    bool xbrlParsed = false;
    std::string parseNote;
    std::optional<double> totalShares;
    std::vector<ShareholdingCategory> categories;
    /// Key "PromoterAndPromoterGroup" / "Public" / "NonPromoterNonPublic" totals when present in XBRL.
    std::vector<ShareholdingCategory> summaryCategories;
};

struct ShareholdingData {
    DatasetMeta meta;      ///< listing rows
    DatasetMeta xbrlMeta;  ///< XBRL downloads/parses
    std::vector<ShareholdingReport> reports;
    std::size_t xbrlDownloaded = 0;
    std::size_t xbrlFailed = 0;
    bool truncated = false;  ///< XBRL limit reached before all reports
};

}  // namespace stockdata
