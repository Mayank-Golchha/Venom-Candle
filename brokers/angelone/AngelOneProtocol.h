// Angel One SmartAPI protocol translation.
//
// Pure, allocation-light helpers that convert Angel One SmartAPI messages into
// source-neutral shapes used by the adapter. No networking here; no `vc` types
// are redefined. Timestamps are Unix epoch nanoseconds UTC everywhere.
//
// Official references (checked against current docs):
//   WebSocket 2.0:  https://smartapi.angelbroking.com/docs/WebSocket2
//   Historical:     https://smartapi.angelbroking.com/docs/Historical
//   Instruments:    https://smartapi.angelbroking.com/docs/Instruments
// Reference implementation: angel-one/smartapi-python (smartWebSocketV2.py)
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "data/MarketDepth.h" // vc::MarketDepthLevel (not redefined here)
#include "data/OptionChain.h" // vc::OptionRight (not redefined here)

namespace vc::brokers::angelone {

// ---------------------------------------------------------------------------
// Exchange / segment mapping
// ---------------------------------------------------------------------------

// Angel One exchange segment. `restSegment` is used for REST `exchange` fields
// and scrip-master `exch_seg`; `webSocketType` is the numeric `exchangeType`
// used by SmartStream.
struct ExchangeInfo {
    int webSocketType = 1;      // nse_cm
    std::string restSegment = "NSE";
};

// Map a vc::Instrument::exchange / Angel One segment to canonical Angel One
// values. Accepts NSE/NFO/BSE/BFO/MCX/NCX/CDE (any case), common aliases
// (BOM->BSE, NSE_FO->NFO, NSE_CM->NSE, BSE_CM->BSE, BSE_FO->BFO, MCX_FO->MCX,
// NCX_FO->NCX, CDE_FO->CDE, CDS->NCX, CUR->NCX), and numeric ws type strings.
// Unknown/empty -> NSE.
[[nodiscard]] ExchangeInfo exchangeInfo(std::string_view exchange) noexcept;
[[nodiscard]] std::string canonicalExchange(std::string_view exchange) noexcept;

// ws exchangeType -> price divisor. Official: currency segments divide by
// 10000000.0 (four decimals), everything else by 100 (paise). NCX_FO=7, CDE_FO=13.
[[nodiscard]] double priceScaleForExchangeType(int webSocketType) noexcept;

// ---------------------------------------------------------------------------
// Time (Unix epoch nanoseconds UTC)
// ---------------------------------------------------------------------------

inline constexpr std::int64_t kNsPerSecond = 1'000'000'000LL;
inline constexpr std::int64_t kNsPerMilli = 1'000'000LL;
inline constexpr std::int64_t kMsPerSecond = 1'000LL;
// Angel One India operates in IST = UTC+05:30.
inline constexpr std::int64_t kIstOffsetMinutes = 330;

// Days from civil date (Howard Hinnant's algorithm); epoch 1970-01-01 -> 0.
[[nodiscard]] std::int64_t daysFromCivil(int year, unsigned month, unsigned day) noexcept;
void civilFromDays(std::int64_t days, int& year, unsigned& month, unsigned& day) noexcept;

// epoch milliseconds -> epoch nanoseconds.
[[nodiscard]] constexpr std::int64_t msToNs(std::int64_t ms) noexcept { return ms * kNsPerMilli; }
[[nodiscard]] constexpr std::int64_t secToNs(std::int64_t sec) noexcept { return sec * kNsPerSecond; }

// Parse an ISO-8601 / Angel One timestamp into epoch ns UTC. Accepts
// "YYYY-MM-DD", "YYYY-MM-DD[T ]HH:MM[:SS[.frac]]" and an optional zone
// suffix "Z" | "+HH:MM" | "-HH:MM" | "+HHMM" | "+HH". When no zone is present,
// `defaultOffsetMinutes` is assumed (Angel One historical data uses IST=+330).
// Returns nullopt on malformed input.
[[nodiscard]] std::optional<std::int64_t> parseTimestampNs(std::string_view text,
                                                           std::int64_t defaultOffsetMinutes = 0) noexcept;

// Format epoch ns in IST as "yyyy-MM-dd HH:mm" (Angel One historical request
// `fromdate`/`todate`; Angel One interprets these in exchange-local IST).
[[nodiscard]] std::string formatIstDateTime(std::int64_t epochNs);
// Format epoch ns in UTC as ISO-8601 "yyyy-MM-ddTHH:MM:SSZ" (diagnostics).
[[nodiscard]] std::string formatUtcIso(std::int64_t epochNs);

// Angel One expiry date: "25JAN2024" (DDMMMYYYY), "25JAN24" (DDMMMYY) or
// "2024-01-25" (ISO). Converted to epoch ns at 15:30 IST == 10:00 UTC on the
// expiry day (NSE/BSE F&O close). Returns nullopt if unparseable.
[[nodiscard]] std::optional<std::int64_t> parseExpiryNs(std::string_view text) noexcept;
// epoch ns -> Angel One "DDMMMYYYY" (IST calendar day).
[[nodiscard]] std::string formatExpiryAngelOne(std::int64_t expiryNs);
// epoch ns -> Angel One "DDMMMYY" (IST calendar day, for symbol matching).
[[nodiscard]] std::string formatExpiryShort(std::int64_t expiryNs);

// Floor-division bucket start (matches vc::Timeframe::bucketStart semantics).
[[nodiscard]] std::int64_t bucketStartNs(std::int64_t timestampNs, std::int64_t intervalNs) noexcept;

// ---------------------------------------------------------------------------
// Historical intervals (Angel One getCandleData `interval`)
// ---------------------------------------------------------------------------

struct CandleInterval {
    const char* name;         // Angel One enum string
    std::int64_t seconds;     // bucket length
    int maxDaysPerRequest;    // official max days in one request
};

inline constexpr std::array<CandleInterval, 8> kCandleIntervals = {{
    {"ONE_MINUTE", 60, 30},
    {"THREE_MINUTE", 180, 60},
    {"FIVE_MINUTE", 300, 100},
    {"TEN_MINUTE", 600, 100},
    {"FIFTEEN_MINUTE", 900, 200},
    {"THIRTY_MINUTE", 1800, 200},
    {"ONE_HOUR", 3600, 400},
    {"ONE_DAY", 86400, 2000},
}};

// Keep each date range one day under Angel One's published cap. The API's
// endpoints have minute precision and are inclusive, so exact-cap windows can
// cross the provider's interpretation of the limit at boundary times.
inline constexpr int kHistoryRangeSafetyDays = 1;

// Pick the fetch interval for a requested timeframe.
//   `native=true`  -> requested seconds exactly match an Angel One interval.
//   `native=false` -> `interval` is the finest native interval shorter than the
//                     request; caller must re-bucket results into `requestedSeconds`.
// Returns nullopt when the requested timeframe is finer than ONE_MINUTE.
struct IntervalChoice {
    CandleInterval interval{};
    bool native = true;
    std::int64_t requestedSeconds = 60;
};
[[nodiscard]] std::optional<IntervalChoice> chooseCandleInterval(std::int64_t requestedSeconds) noexcept;

// ---------------------------------------------------------------------------
// Instrument / scrip master
// ---------------------------------------------------------------------------

// Parsed Angel One trading symbol for F&O options. NSE F&O symbol layout:
//   <UNDERLYING><DDMMMYY><STRIKE><CE|PE>   e.g. BANKNIFTY25JAN2769800CE
struct OptionSymbolInfo {
    bool isOption = false;
    vc::OptionRight right = vc::OptionRight::Call; // CE -> Call, PE -> Put
    double strike = 0.0;                           // rupees (symbol is unscaled)
    std::string underlying;                        // e.g. BANKNIFTY
    std::string expiryRaw;                         // e.g. 25JAN27
    std::optional<std::int64_t> expiryNs;          // 15:30 IST == 10:00 UTC
};
[[nodiscard]] OptionSymbolInfo parseOptionSymbol(std::string_view symbol) noexcept;

// True for Angel One instrumenttype values that denote options (OPTIDX, OPTSTK,
// OPTFUT, OPTCUR, CE, PE...). instrumenttype for plain options on real dumps is
// OPTIDX/OPTSTK; CE/PE appear on some segments.
[[nodiscard]] bool isOptionInstrumentType(std::string_view instrumentType) noexcept;

// ---------------------------------------------------------------------------
// SmartStream V2 binary packet (little endian). Official layout (Section-1).
// ---------------------------------------------------------------------------

struct BookLevel {
    double price = 0.0;   // rupees (or currency unit); scaled from paise
    double quantity = 0.0;
    int orders = 0;
};

struct LivePacket {
    int subscriptionMode = 0;    // 1 LTP, 2 QUOTE, 3 SNAP_QUOTE, 4 DEPTH
    int exchangeType = 0;
    std::string_view token;      // view into source buffer; null-padded 25-byte field
    // Section-1
    std::int64_t sequenceNumber = 0;
    std::int64_t exchangeTimestampMs = 0;   // epoch ms; "not available" for indices
    double lastTradedPrice = 0.0;           // scaled to currency unit
    bool hasLastTradedPrice = false;
    // QUOTE / SNAP_QUOTE (mode 2/3)
    std::int64_t lastTradedQuantity = 0;
    bool hasLastTradedQuantity = false;
    double averageTradedPrice = 0.0;
    std::int64_t volumeTradedToday = 0;     // cumulative day volume
    bool hasVolumeTraded = false;
    double totalBuyQuantity = 0.0;
    double totalSellQuantity = 0.0;
    double openPrice = 0.0;
    double highPrice = 0.0;
    double lowPrice = 0.0;
    double closePrice = 0.0;
    bool hasDayOhlc = false;
    // SNAP_QUOTE (mode 3)
    std::int64_t lastTradedTimestampMs = 0;
    std::int64_t openInterest = 0;
    bool hasOpenInterest = false;
    // Official note: open-interest-change% is a dummy field in mode 3.
    double upperCircuitLimit = 0.0;
    double lowerCircuitLimit = 0.0;
    double week52High = 0.0;
    double week52Low = 0.0;
    // Best five (mode 3, Section-2). bids sorted as sent; count<=5.
    std::array<BookLevel, 5> bestBids{};
    std::array<BookLevel, 5> bestAsks{};
    int bestBidCount = 0;
    int bestAskCount = 0;
    bool hasBestFive = false;
};

inline constexpr std::size_t kLiveTokenFieldSize = 25;
inline constexpr std::size_t kLivePacketMinSize = 51;   // LTP packet
inline constexpr std::size_t kLivePacketQuoteSize = 123;
inline constexpr std::size_t kLivePacketSnapSize = 379;
inline constexpr int kSubscriptionModeLtp = 1;
inline constexpr int kSubscriptionModeQuote = 2;
inline constexpr int kSubscriptionModeSnapQuote = 3;
inline constexpr int kSubscriptionModeDepth20 = 4;   // SDK DEPTH; not in core docs table

// Parse a SmartStream V2 binary packet. Returns false for short/unknown packets.
// `token` in `out` references memory inside `data`; copy if it must outlive it.
[[nodiscard]] bool parseLivePacket(std::span<const std::byte> data, LivePacket& out) noexcept;

// Parse a mode-4 depth-20 packet: 20 buy + 20 sell 10-byte records after the
// 43-byte header. Writes up to `out.size()` combined snapshot levels and
// returns the level count (0 on malformed). Layout per official SDK.
[[nodiscard]] std::size_t parseDepth20Packet(std::span<const std::byte> data,
                                             std::span<vc::MarketDepthLevel> out) noexcept;

// Convert parsed best-five into a combined depth snapshot appended into `out`
// (cleared first). Bids `{price,size,0}`, asks `{price,0,size}`.
void bestFiveToDepth(const LivePacket& packet, std::vector<vc::MarketDepthLevel>& out);

} // namespace vc::brokers::angelone
