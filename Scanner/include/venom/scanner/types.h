#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace vc::scanner {

using TimestampNs = std::int64_t;   // nanoseconds since Unix epoch, UTC
using InstrumentId = std::uint32_t;
using DurationNs = std::int64_t;

inline constexpr InstrumentId kInvalidInstrument = std::numeric_limits<InstrumentId>::max();
inline constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
inline constexpr double kInf = std::numeric_limits<double>::infinity();
inline constexpr TimestampNs kNoTimestamp = 0;

[[nodiscard]] inline bool finite(double value) noexcept
{
    return std::isfinite(value);
}

// A value that explicitly distinguishes "missing" from zero. This is the unit
// exchanged between the expression VM and prepared data columns.
struct Value {
    double number = kNaN;
    bool valid = false;

    constexpr Value() = default;
    constexpr Value(double v) : number(v), valid(std::isfinite(v)) {}
    constexpr Value(double v, bool ok) : number(v), valid(ok) {}

    [[nodiscard]] static constexpr Value missing() noexcept { return Value{}; }
    [[nodiscard]] static constexpr Value of(double v) noexcept { return Value{v}; }
    [[nodiscard]] static constexpr Value of(double v, bool ok) noexcept { return Value{v, ok}; }
    [[nodiscard]] constexpr bool operator==(const Value&) const noexcept = default;
};

enum class AssetClass : std::uint8_t {
    Unknown = 0,
    Equity,
    Future,
    Option,
    Index,
    Etf,
    Commodity,
    Currency,
    Bond,
    Other
};

enum class OptionRight : std::uint8_t { Call = 0, Put = 1, Unknown = 2 };

enum class MarketStatus : std::uint8_t {
    Unknown = 0,
    PreOpen,
    Open,
    Closed,
    Halted,
    Auction
};

enum class DataStatus : std::uint8_t { Actual = 0, Estimated = 1, Derived = 2, Unknown = 3 };

enum class TradeSide : std::uint8_t { Unknown = 0, Buy = 1, Sell = 2 };

enum class Timeframe : std::uint8_t {
    Tick = 0,
    Second1,
    Second5,
    Minute1,
    Minute5,
    Minute15,
    Hour1,
    Day1,
    Week1,
    Month1
};

inline constexpr std::size_t kTimeframeCount = 10;

[[nodiscard]] constexpr std::string_view timeframeName(Timeframe tf) noexcept
{
    switch (tf) {
    case Timeframe::Tick: return "tick";
    case Timeframe::Second1: return "1s";
    case Timeframe::Second5: return "5s";
    case Timeframe::Minute1: return "1m";
    case Timeframe::Minute5: return "5m";
    case Timeframe::Minute15: return "15m";
    case Timeframe::Hour1: return "1h";
    case Timeframe::Day1: return "1d";
    case Timeframe::Week1: return "1w";
    case Timeframe::Month1: return "1M";
    }
    return "1d";
}

[[nodiscard]] constexpr std::size_t timeframeIndex(Timeframe tf) noexcept
{
    return static_cast<std::size_t>(tf);
}

// Timestamps are UTC nanoseconds. The host supplies the session in local wall
// time as well as the UTC offset so that intraday conditions can be evaluated
// without the scanner guessing a timezone.
struct SessionInfo {
    TimestampNs sessionOpen = kNoTimestamp;
    TimestampNs sessionClose = kNoTimestamp;
    int timezoneOffsetMinutes = 0; // local = UTC + offset
    bool isTradingDay = true;
    bool isExpiryDay = false;
    TimestampNs expiryTimestamp = kNoTimestamp;
    std::string calendarId;
};

struct InstrumentInfo {
    InstrumentId id = kInvalidInstrument;
    std::string symbol;
    std::string name;
    std::string exchange;
    std::string currency = "INR";
    AssetClass assetClass = AssetClass::Equity;
    std::string sector;
    std::string industry;
    double lotSize = 1.0;
    double tickSize = 0.01;
    double contractMultiplier = 1.0;
    bool isIndex = false;
    bool supportsOptions = false;
};

struct Candle {
    TimestampNs openTime = kNoTimestamp;
    double open = kNaN;
    double high = kNaN;
    double low = kNaN;
    double close = kNaN;
    double volume = kNaN;
    double turnover = kNaN;
    double openInterest = kNaN;

    [[nodiscard]] bool isValid() const noexcept { return finite(open) && finite(high) && finite(low) && finite(close); }
    [[nodiscard]] bool bullish() const noexcept { return isValid() && close >= open; }
    [[nodiscard]] double range() const noexcept { return high - low; }
    [[nodiscard]] double typical() const noexcept { return (high + low + close) / 3.0; }
    [[nodiscard]] double median() const noexcept { return (high + low) / 2.0; }

    void merge(const Candle& later) noexcept
    {
        if (!finite(high) || later.high > high) high = later.high;
        if (!finite(low) || later.low < low) low = later.low;
        close = later.close;
        if (finite(later.volume)) volume = finite(volume) ? volume + later.volume : later.volume;
        if (finite(later.turnover)) turnover = finite(turnover) ? turnover + later.turnover : later.turnover;
        openInterest = later.openInterest;
    }
};

struct Tick {
    TimestampNs timestamp = kNoTimestamp;
    double price = kNaN;
    double quantity = kNaN;
    TradeSide side = TradeSide::Unknown;
    std::uint64_t sequence = 0;
};

struct Trade {
    TimestampNs timestamp = kNoTimestamp;
    double price = kNaN;
    double quantity = kNaN;
    TradeSide side = TradeSide::Unknown;
    double value = kNaN; // price * quantity when supplied
    std::uint64_t sequence = 0;
};

struct DepthLevel {
    double price = kNaN;
    double quantity = kNaN;
    std::uint32_t orders = 0;
};

inline constexpr std::size_t kMaxDepthLevels = 20;

struct OrderBook {
    TimestampNs timestamp = kNoTimestamp;
    std::array<DepthLevel, kMaxDepthLevels> bids{};
    std::array<DepthLevel, kMaxDepthLevels> asks{};
    std::uint8_t bidCount = 0;
    std::uint8_t askCount = 0;

    [[nodiscard]] bool valid() const noexcept { return bidCount > 0 && askCount > 0; }
};

// One externally supplied snapshot. Missing numbers must remain NaN; they are
// never interpreted as zero. `timestamp` is the exchange/source timestamp.
struct MarketSnapshot {
    TimestampNs timestamp = kNoTimestamp;
    double last = kNaN;
    double open = kNaN;
    double high = kNaN;
    double low = kNaN;
    double close = kNaN;
    double prevClose = kNaN;
    double bid = kNaN;
    double ask = kNaN;
    double bidQty = kNaN;
    double askQty = kNaN;
    double lastQty = kNaN;
    double volume = kNaN;
    double avgPrice = kNaN;
    double turnover = kNaN;
    double vwap = kNaN;
    double openInterest = kNaN;
    double prevOpenInterest = kNaN;
    double settlementPrice = kNaN;
    double upperCircuit = kNaN;
    double lowerCircuit = kNaN;
    double dayHigh = kNaN;
    double dayLow = kNaN;
    MarketStatus status = MarketStatus::Unknown;

    [[nodiscard]] double spread() const noexcept
    {
        return (finite(bid) && finite(ask) && ask >= bid) ? ask - bid : kNaN;
    }
    [[nodiscard]] double mid() const noexcept
    {
        return (finite(bid) && finite(ask)) ? (bid + ask) * 0.5 : kNaN;
    }
};

// Fields are resolved from the current bar first, then from a snapshot whose
// timestamp is not later than the evaluation time. Historical scans therefore
// cannot see a snapshot from the future.
enum class MarketField : std::uint16_t {
    Last = 0,
    Open,
    High,
    Low,
    Close,
    PrevClose,
    Change,
    ChangePct,
    Volume,
    Turnover,
    Vwap,
    AvgPrice,
    Bid,
    Ask,
    BidQty,
    AskQty,
    LastQty,
    Spread,
    SpreadPct,
    Microprice,
    OpenInterest,
    PrevOpenInterest,
    OiChangePct,
    DayHigh,
    DayLow,
    PrevDayHigh,
    PrevDayLow,
    GapPct,
    GapUp,
    GapDown,
    UpperCircuit,
    LowerCircuit,
    SettlementPrice,
    Timestamp,
    RelativeVolume,
    VolumeSurge,
    ConsecutiveBull,
    ConsecutiveBear,
    LargeCandle,
    NewIntradayHigh,
    NewIntradayLow,
    PriceVelocity,
    TickMomentum,
    ShortTermVolatility,
    TradeImbalance,
    CumDelta,
    LargeTradeRatio,
    BidAskImbalance,
    DepthImbalance,
    SpreadWidening,
    LiquidityDisappearance,
    TradeFrequency,
    AvgTradeSize,
    DayRangePct,
    DistFromDayHighPct,
    DistFromDayLowPct,
    DistFromVwapPct,
    DistFromVwapStd,
    VwapCrossAbove,
    VwapCrossBelow,
    HigherHigh,
    HigherLow,
    LowerHigh,
    LowerLow,
    IsOption,
    IsFuture
};

} // namespace vc::scanner
