// Groww Trading API protocol translation.
//
// Everything in this file is deterministic and testable: no sockets, no
// threads and no vendor session state. It contains the pieces worth testing in
// isolation:
//
//   * exchange/segment helpers and the Groww symbol layout,
//   * IST date helpers used by history and the option-chain endpoints,
//   * history interval selection with Groww's per-request day caps,
//   * the instrument-master CSV parser, and
//   * the SHA-256 checksum used by the API-key login flow.
//
// Nothing here redefines a `vc` type.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "data/Candle.h"
#include "data/Instrument.h"
#include "data/OptionChain.h"

namespace vc::brokers::groww {

// Groww's REST quote exposes five real market-depth levels per side.
inline constexpr std::size_t kMaxDepthLevels = 5;

// /v1/live-data/ltp and /v1/live-data/ohlc accept up to 50 instruments.
inline constexpr std::size_t kMaxInstrumentsPerLtpRequest = 50;

// Groww's feed/token documents 1000 live subscriptions per session.
inline constexpr std::size_t kMaxLiveSubscriptions = 1'000;

// ---------------------------------------------------------------------------
// Exchanges and segments
// ---------------------------------------------------------------------------

enum class Segment : std::uint8_t { Cash, Fno };

// Accepts "CASH", "FNO" and the common aliases (EQ, NSE_EQ, NFO, ...).
[[nodiscard]] std::optional<Segment> parseSegment(std::string_view name) noexcept;
[[nodiscard]] std::string_view segmentName(Segment segment) noexcept;

// Canonical exchange name ("NSE", "BSE", ...) for an alias. Returns the
// upper-cased input for unknown exchanges and an empty string for blank input.
[[nodiscard]] std::string canonicalExchange(std::string_view exchange);

// True for instrument types that belong to the FNO segment.
[[nodiscard]] bool isDerivativeType(std::string_view instrumentType) noexcept;

// ---------------------------------------------------------------------------
// Small string helpers used to build request URLs and cache keys
// ---------------------------------------------------------------------------

[[nodiscard]] std::string urlEncode(std::string_view text);

// "NSE_RELIANCE" — the key used by /v1/live-data/ltp.
[[nodiscard]] std::string ltpKey(std::string_view exchange,
                                 std::string_view tradingSymbol);

// "NSE:RELIANCE" — the key used by the adapter's internal indexes.
[[nodiscard]] std::string quoteKey(std::string_view exchange,
                                   std::string_view tradingSymbol);

// ---------------------------------------------------------------------------
// Dates and resolutions
// ---------------------------------------------------------------------------

// Formats `ns` as an IST wall-clock string: "YYYY-MM-DD HH:MM:SS". This is the
// format Groww's historical start_time/end_time parameters expect.
[[nodiscard]] std::string formatDateTimeIst(std::int64_t ns);

// Formats the UTC calendar date of `ns`: "YYYY-MM-DD".
[[nodiscard]] std::string formatDateUtc(std::int64_t ns);

// Parses "YYYY-MM-DD" to midnight UTC nanoseconds. Returns 0 on failure.
[[nodiscard]] std::int64_t parseDateToNs(std::string_view yyyyMmDd) noexcept;

// Parses Groww candle/quote timestamps ("YYYY-MM-DD HH:MM:SS", IST).
[[nodiscard]] std::int64_t parseDateTimeIst(std::string_view text) noexcept;

// Parses "YYYY-MM-DDTHH:MM:SS", an explicit offset ("+0530", "+05:30", "Z")
// or a bare wall-clock string interpreted as IST. Returns 0 on failure.
[[nodiscard]] std::int64_t parseIsoTimestamp(std::string_view text) noexcept;

// Parses an epoch timestamp in milliseconds (Groww's last_trade_time). Values
// below 1e11 are treated as seconds. Returns 0 on failure.
[[nodiscard]] std::int64_t parseEpochMillis(std::string_view text) noexcept;

struct Resolution {
    bool intraday = true;
    std::string intervalName = "1minute";
    std::int64_t sourceSeconds = 60;
    std::int64_t requestedSeconds = 60;
    bool native = true;
    // Groww's documented per-request caps minus a one-day safety margin.
    int maxDaysPerRequest = 29;
};

// Picks the best Groww interval for a chart timeframe. Returns nullopt for
// sub-minute requests. Non-native timeframes are re-bucketed by the adapter.
[[nodiscard]] std::optional<Resolution>
chooseResolution(std::int64_t requestedSeconds) noexcept;

// ---------------------------------------------------------------------------
// Instrument master
// ---------------------------------------------------------------------------

struct InstrumentRecord {
    vc::Instrument instrument;
    std::string exchange;       // NSE, BSE, ...
    std::string segment;        // CASH or FNO
    std::string instrumentType; // EQ, IDX, FUT, CE, PE
    std::string underlyingCode; // normalized underlying for derivatives
    std::string growwSymbol;    // NSE-RELIANCE, NSE-NIFTY-30Sep25-24650-CE
    std::string tradingSymbol;  // RELIANCE, NIFTY25SEP24650CE
    std::string exchangeToken;  // numeric token, or the index name
    std::int64_t expiryNs = 0;
    double strike = 0.0;
    vc::OptionRight right = vc::OptionRight::Call;
    bool isOption = false;
    bool isFuture = false;
    bool isIndex = false;
};

// Parses Groww's public instrument CSV. Rows without a usable symbol or
// exchange are ignored. Returns false when no usable row was found.
[[nodiscard]] bool parseInstrumentCsv(std::string_view csv,
                                      std::vector<InstrumentRecord>& out);

// Normalizes an underlying name for option matching: upper-case, strips
// spaces/hyphens and exchange prefixes, and applies the common index aliases.
[[nodiscard]] std::string underlyingCode(std::string_view symbol) noexcept;

// Compact strike rendering used to build derivative symbols.
[[nodiscard]] std::string formatStrikeCompact(double strike);

// SHA-256 of `text` as lower-case hex. Used for the Groww login checksum
// (SHA-256 of api_secret + epoch_seconds).
[[nodiscard]] std::string sha256Hex(std::string_view text);

} // namespace vc::brokers::groww
