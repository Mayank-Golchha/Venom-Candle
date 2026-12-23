#pragma once

#include <optional>
#include <string>
#include <vector>

#include "stockdata/DataStatus.h"

namespace stockdata {

/// One option leg (call or put) of the NSE option chain.
struct OptionLeg {
    std::string identifier;
    std::string expiryDate;  ///< as returned inside the leg (DD-MM-YYYY)
    std::string optionType;  ///< CE / PE when present on the leg
    std::string underlying;
    std::optional<double> lastPrice;
    std::optional<double> change;
    std::optional<double> pChange;
    std::optional<double> openInterest;
    std::optional<double> changeInOpenInterest;
    std::optional<double> pChangeInOpenInterest;
    std::optional<double> totalTradedVolume;
    std::optional<double> impliedVolatility;  ///< %; source may send 0 when not computed
    std::optional<double> strikePrice;
    std::optional<double> underlyingValue;
    std::optional<double> buyPrice1;
    std::optional<double> buyQuantity1;
    std::optional<double> sellPrice1;
    std::optional<double> sellQuantity1;
    std::optional<double> totalBuyQuantity;
    std::optional<double> totalSellQuantity;
};

struct OptionChainRow {
    double strikePrice = 0.0;  ///< always present at source; rows without a strike are dropped and noted
    bool hasCe = false;
    bool hasPe = false;
    OptionLeg ce;
    OptionLeg pe;
};

struct OptionChain {
    DatasetMeta meta;
    std::string symbol;
    std::string instrumentKind;  ///< "Indices" or "Equity" (as sent)
    std::string expiryDate;      ///< expiry requested
    std::string timestamp;       ///< source timestamp
    std::optional<double> underlyingValue;
    std::vector<std::string> expiryDates;
    std::vector<double> strikePrices;
    std::vector<OptionChainRow> rows;
    std::optional<double> totalCeOpenInterest;
    std::optional<double> totalPeOpenInterest;
    std::optional<double> totalCeVolume;
    std::optional<double> totalPeVolume;
};

/// One active F&O contract from getSymbolDerivativesData.
struct FnoContractQuote {
    std::string identifier;
    std::string instrumentType;  ///< FUTIDX, OPTIDX, FUTSTK, OPTSTK, ...
    std::string expiryDate;      ///< raw DD-MMM-YYYY
    std::string optionType;      ///< CE / PE / XX
    std::optional<double> strikePrice;
    std::optional<double> lastPrice;
    std::optional<double> change;
    std::optional<double> openPrice;
    std::optional<double> highPrice;
    std::optional<double> lowPrice;
    std::optional<double> closePrice;
    std::optional<double> openInterest;
    std::optional<double> changeInOpenInterest;
    std::string underlying;
};

/// Standalone result of the active F&O contract-quotes endpoint (no option chain or
/// contract-info lookup). Returned by StockDataEngine::fetchDerivativeQuotes.
struct DerivativeQuotes {
    DatasetMeta meta;
    std::string symbol;
    bool isIndex = false;
    std::string quotesTimestamp;  ///< source timestamp (raw, e.g. "22-Dec-2026 15:45:00")
    std::vector<FnoContractQuote> quotes;
};

/// Standalone result of the option-chain contract-info endpoint (available expiries/strikes).
/// Returned by StockDataEngine::fetchDerivativeContracts. No option-chain rows are fetched.
struct DerivativeContracts {
    DatasetMeta meta;
    std::string symbol;
    std::vector<std::string> expiryDates;  ///< as returned by the source, nearest first
    std::vector<double> strikePrices;       ///< sorted ascending
};

/// Full derivatives bundle used by fetchStock()/fetchDerivatives(). Each component can also
/// be fetched on its own with fetchDerivativeQuotes(), fetchDerivativeContracts() and
/// fetchOptionChain().
struct DerivativesData {
    DatasetMeta meta;          ///< active contract quotes
    DatasetMeta contractsMeta; ///< expiry/strike contract info
    DatasetMeta chainMeta;     ///< option chain v3
    std::string symbol;
    bool isIndex = false;
    std::string quotesTimestamp;
    std::vector<FnoContractQuote> quotes;
    std::vector<std::string> expiryDates;
    std::vector<double> strikePrices;
    OptionChain optionChain;
    bool optionChainRequested = false;
};

}  // namespace stockdata
