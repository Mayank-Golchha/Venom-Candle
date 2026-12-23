#pragma once

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "stockdata/DataStatus.h"

namespace stockdata {

/// One XBRL fact/context pair from an exchange filing instance.
struct XbrlFact {
    std::string conceptName;   ///< local element name, e.g. "RevenueFromOperations"
    std::string contextRef;
    std::string unit;          ///< unitRef, e.g. "INR" or "INRPerShare"
    std::string decimals;      ///< e.g. "-7", "INF"
    std::string valueRaw;      ///< text exactly as in the instance
    std::optional<double> value;  ///< numeric value in the unit above (INR, not crore)
    std::string periodStart;   ///< context duration start (ISO), empty for instants
    std::string periodEnd;     ///< context duration end (ISO), empty for instants
    std::string instant;       ///< context instant (ISO) for balance-sheet facts
    bool dimensional = false;  ///< context carries segment/category dimensions
    std::vector<std::string> dimensions;
    bool primaryPeriod = false;  ///< belongs to the statement's headline period (dimension-free)
};

/// A financial-result filing. One entry per exchange listing row (integrated or legacy),
/// merged/deduplicated across both listings. Revised filings stay linked to the same
/// (periodEnd, basis) logical quarter via `supersededBy` and are never counted as a new quarter.
struct FinancialStatement {
    std::string seqId;          ///< exchange sequence id (dedupe key inside a source)
    std::string symbol;
    std::string isin;
    std::string companyName;
    std::string basis;          ///< "Consolidated" | "Standalone" | "Unknown"
    std::string filingNature;   ///< "Original" | "Revised" (type_Sub / revision marker)
    std::string audited;        ///< "Audited" | "Un-Audited" | as reported
    std::string resultType;     ///< "Quarterly" | "Annual" | "Integrated Filing- Financials"
    std::string relatingTo;     ///< legacy "relatingTo" e.g. "Second Quarter", "Annual"
    std::string sourceKind;     ///< "integrated" | "legacy"
    std::string periodStart;    ///< ISO; from listing dates or XBRL duration
    std::string periodEnd;      ///< ISO period end date (qe_Date / toDate)
    bool cumulative = false;    ///< listing says Cumulative; or headline context spans > ~110 days
    bool headlineIsCumulative = false;  ///< XBRL headline period is YTD rather than a single quarter

    std::string broadcastAt;    ///< broadcast_Date / broadCastDate (raw)
    std::string filedAt;        ///< filingDate / creation_Date (raw)
    std::string revisedAt;      ///< revised_Date (raw)
    std::string revisedRemark;  ///< revision_Remark
    std::string xbrlUrl;
    std::string ixbrlUrl;
    std::string pdfUrl;
    std::string attachmentSize;

    // Headline XBRL figures (dimension-free, headline duration). nullopt when the tag is absent.
    bool xbrlAvailable = false;  ///< listing carries a usable XBRL URL
    bool xbrlFetched = false;    ///< instance downloaded
    bool xbrlParsed = false;     ///< instance parsed into facts
    std::string currency = "INR";
    std::optional<double> revenue;
    std::optional<double> expenses;
    std::optional<double> profitBeforeTax;
    std::optional<double> netProfit;
    std::optional<double> epsBasic;
    std::optional<double> epsDiluted;
    std::optional<double> financeCosts;
    std::optional<double> depreciation;
    std::optional<double> assets;
    std::optional<double> cashAndCashEquivalents;
    std::string xbrlPeriodStart;  ///< headline duration start
    std::string xbrlPeriodEnd;    ///< headline duration end
    std::string parseNote;        ///< parse/extraction diagnostics

    // Logical-quarter linkage.
    bool canonicalForPeriod = false;  ///< latest filing for (periodEnd, basis); false for superseded originals
    std::string supersededBy;         ///< seqId of the canonical filing when this one is superseded

    std::vector<XbrlFact> facts;  ///< all dimension-free and dimensional facts parsed
};

struct FinancialData {
    DatasetMeta integratedMeta;  ///< integrated filings listing
    DatasetMeta legacyMeta;      ///< legacy listings (quarterly + annual)
    DatasetMeta xbrlMeta;        ///< XBRL instance downloads/parses
    std::vector<FinancialStatement> filings;  ///< all listing rows (original + revised, standalone + consolidated)
    std::size_t canonicalPeriodCount = 0;     ///< number of logical (periodEnd, basis) periods
    std::size_t xbrlDownloaded = 0;
    std::size_t xbrlFailed = 0;
    bool truncated = false;  ///< XBRL download limit reached before all available filings
};

/// Pointers to the canonical (latest) filing per (periodEnd, basis), sorted by periodEnd descending.
std::vector<const FinancialStatement*> canonicalFilings(const FinancialData& data);

}  // namespace stockdata
