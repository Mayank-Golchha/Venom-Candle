#pragma once

#include <string>

namespace stockdata {

/// Per-call request. Defaults fetch the full equity profile (except derivatives, which are
/// opt-in because they are only relevant to F&O underlyings).
struct StockDataRequest {
    std::string symbol;
    std::string exchange = "NSE";
    std::string series = "EQ";  ///< used for quote lookup only

    bool includeQuote = true;
    bool includeIntraday = false;  ///< current/last session 1-day chart (not historical intraday)

    // Historical EOD prices
    bool includeHistoricalPrices = true;
    std::string historyFrom;  ///< ISO "YYYY-MM-DD" (or "earliest"); empty -> engine default (2 years)
    std::string historyTo;    ///< ISO "YYYY-MM-DD"; empty -> today (IST)
    bool archiveBackfill = true;  ///< fill suspected missing sessions from EOD bhavcopy archives

    // Financial results
    bool includeFinancials = true;
    int financialsMaxXbrl = 24;  ///< most recent filings to download/parse; -1 = all available

    // Announcements
    bool includeAnnouncements = true;
    std::string announcementsFrom;  ///< DD-MM-YYYY or YYYY-MM-DD; optional
    std::string announcementsTo;

    // Shareholding pattern
    bool includeShareholding = true;
    int shareholdingMaxXbrl = 8;  ///< most recent SHP XBRL instances to parse; -1 = all

    // Derivatives (F&O)
    bool includeDerivatives = false;
    std::string derivativeExpiry;  ///< DD-MMM-YYYY, DD-MM-YYYY or YYYY-MM-DD; empty -> nearest expiry

    // Other corporate datasets
    bool includeCorporateActions = true;  ///< actions, board meetings, event calendar, annual reports
    bool includeGovernance = true;        ///< credit ratings, insider trading, pledged shares

    /// Optional BSE scrip code. When EngineOptions::enableBseFallback is true and a scrip code is
    /// given, a failed NSE shareholding listing is retried once against BSE's verified
    /// shareholding route (never bypassing 401/403). No BSE quote route was verified, so BSE is
    /// never used to fabricate a quote.
    std::string bseScripCode;

    static StockDataRequest forSymbol(const std::string& symbol) {
        StockDataRequest r;
        r.symbol = symbol;
        return r;
    }
};

}  // namespace stockdata
