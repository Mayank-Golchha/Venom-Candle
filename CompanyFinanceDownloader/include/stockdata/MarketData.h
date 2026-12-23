#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "stockdata/DataStatus.h"

namespace stockdata {

/// Point-in-time equity quote from NSE's getSymbolData response.
/// All numeric fields are optional; `0` is preserved only when the source sent zero.
struct QuoteSnapshot {
    DatasetMeta meta;
    std::string symbol;
    std::string series;
    std::string exchange = "NSE";
    std::string companyName;
    std::string isin;
    std::string identifier;
    std::string marketType;
    std::string listingDate;      ///< raw as reported (e.g. "08-Nov-1995 00:00:00")
    std::string basicIndustry;
    std::string macroSector;
    std::string sector;
    std::string industryInfo;
    std::string indexMembership;
    std::string symbolStatus;
    std::string listingStatus;    ///< secStatus, e.g. "Listed"
    std::string priceBand;        ///< raw string "lower-upper"
    std::string yearHighDate;
    std::string yearLowDate;
    std::string lastUpdateTime;   ///< raw source timestamp

    std::optional<double> lastPrice;
    std::optional<double> previousClose;
    std::optional<double> open;
    std::optional<double> dayHigh;
    std::optional<double> dayLow;
    std::optional<double> averagePrice;
    std::optional<double> vwap;
    std::optional<double> change;
    std::optional<double> pChange;
    std::optional<double> basePrice;
    std::optional<double> yearHigh;
    std::optional<double> yearLow;
    std::optional<double> upperBand;
    std::optional<double> lowerBand;
    std::optional<double> tickSize;
    std::optional<double> issuedSize;
    std::optional<double> faceValue;
    std::optional<double> totalMarketCap;      ///< INR
    std::optional<double> freeFloatMarketCap;  ///< INR (ffmc)
    std::optional<double> totalTradedVolume;   ///< shares
    std::optional<double> totalTradedValue;    ///< INR
    std::optional<double> deliveryQuantity;    ///< shares
    std::optional<double> deliveryPercent;     ///< % of traded quantity
    std::optional<double> applicableMargin;
    std::optional<double> securityVar;
    std::optional<double> dailyVolatility;
    std::optional<double> annualVolatility;
};

/// One EOD candle. Values come either from NSE's historical API or from an exchange bhavcopy
/// archive file; `source` records which. No candle is ever synthesised or interpolated.
struct DailyCandle {
    std::string date;  ///< ISO YYYY-MM-DD trading date
    std::string series;
    std::optional<double> previousClose;
    std::optional<double> open;
    std::optional<double> high;
    std::optional<double> low;
    std::optional<double> lastPrice;
    std::optional<double> close;
    std::optional<double> vwap;
    std::optional<double> tradedQuantity;
    std::optional<double> tradedValue;         ///< INR (see HistoricalPrices::valueCurrency)
    std::optional<double> trades;
    std::optional<double> deliveryQuantity;
    std::optional<double> deliveryPercent;
    std::string source;  ///< "nse.historicalOR" | "nse.archive.udiff" | "nse.archive.legacy" | ...
};

struct HistoricalPrices {
    DatasetMeta meta;
    std::string symbol;
    std::string requestedFrom;  ///< ISO date actually requested from (after defaults)
    std::string requestedTo;
    std::string earliestDate;   ///< earliest candle date obtained
    std::string latestDate;     ///< latest candle date obtained
    std::string valueCurrency = "INR";
    std::vector<DailyCandle> candles;
    /// Weekdays inside [earliestDate, latestDate] that look like trading sessions but have no
    /// candle even after archive backfill. Exchange holidays within this span may appear here;
    /// see meta.notes for the exact explanation.
    std::vector<std::string> suspectedMissingSessions;
    std::vector<std::string> failedWindows;  ///< "YYYY-MM-DD..YYYY-MM-DD" windows that failed after retries
    std::size_t apiWindowsRequested = 0;
    std::size_t apiWindowsFailed = 0;
    std::size_t apiRows = 0;
    std::size_t archiveRows = 0;
    bool truncated = false;  ///< true when probing backwards stopped before requestedFrom
};

struct IntradayPoint {
    std::int64_t epochMs = 0;
    std::string timestampUtc;  ///< derived from epochMs for readability
    double price = 0.0;        ///< source always provides a price for a point
    std::string rawTime;       ///< raw representation from source (optional)
};

struct IntradaySeries {
    DatasetMeta meta;
    std::string identifier;
    std::string name;
    std::string dataAsOf;
    std::optional<double> closePrice;
    std::vector<IntradayPoint> points;
};

}  // namespace stockdata
