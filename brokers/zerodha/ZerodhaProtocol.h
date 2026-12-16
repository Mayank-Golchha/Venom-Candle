// Zerodha Kite Connect v3 protocol translation.
//
// Everything in this file is deterministic and testable: no sockets, no
// threads and no vendor session state. It contains the pieces that are worth
// testing in isolation:
//
//   * the big-endian binary market-data decoder (LTP / quote / full packets,
//     index packets and the five-level market-depth layout),
//   * exchange aliases and the token-derived segment/price divisor,
//   * the JSON subscribe / mode control frames,
//   * IST date helpers used by the historical and quote APIs,
//   * history interval selection with Kite's per-request day caps, and
//   * the instrument-master CSV parser.
//
// Kite prices on the binary feed are integers in paise. The decoder exposes
// rupees as doubles. Nothing here redefines a `vc` type.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "brokers/common/DepthBook.h"
#include "data/Candle.h"
#include "data/Instrument.h"
#include "data/MarketDepth.h"
#include "data/OptionChain.h"

namespace vc::brokers::zerodha {

// Kite's full mode publishes five real depth levels per side.
inline constexpr std::size_t kMaxDepthLevels = 5;

// A single WebSocket subscribe/mode frame is kept small. Kite accepts up to
// 3000 instruments on one connection; chunking only bounds frame size.
inline constexpr std::size_t kMaxInstrumentsPerMessage = 500;

// Kite Connect allows 3000 instruments per WebSocket connection.
inline constexpr std::size_t kMaxInstrumentsPerConnection = 3'000;

// ---------------------------------------------------------------------------
// Exchange segments
// ---------------------------------------------------------------------------

// The low byte of an instrument token carries Kite's exchange segment. The
// value is also used to choose the feed price divisor.
enum class Segment : std::uint8_t {
    Indices = 0,
    Nse = 1,
    Nfo = 2,
    Cds = 3,
    Bse = 4,
    Bfo = 5,
    Bcd = 6,
    Mcx = 7,
    McxSx = 8,
    Nco = 12,
};

// Accepts canonical names ("NSE", "NFO", "BSE", "BFO", "MCX", "CDS", "BCD",
// "INDICES") and common aliases ("NSE_EQ", "NSE_FNO", "NSE_CURRENCY", ...).
[[nodiscard]] std::optional<Segment> parseSegment(std::string_view name) noexcept;
[[nodiscard]] std::string_view segmentName(Segment segment) noexcept;
[[nodiscard]] Segment segmentFromToken(std::uint32_t token) noexcept;

// Feed prices are integers in paise (1/100) for most exchanges, 1/10000 for
// BCD/NCO and 1/10000000 for currency derivatives.
[[nodiscard]] double priceDivisor(std::uint32_t token) noexcept;

// True for exchanges that carry futures/options (NFO, BFO, MCX, CDS, BCD).
[[nodiscard]] bool isDerivativeSegment(std::string_view exchange) noexcept;

// Canonical exchange name for an alias, or an empty string when unknown.
[[nodiscard]] std::string canonicalExchange(std::string_view exchange);

// ---------------------------------------------------------------------------
// Binary market feed
// ---------------------------------------------------------------------------

enum class PacketMode : std::uint8_t {
    Unknown = 0,
    Ltp = 1,
    Quote = 2,
    Full = 3,
    IndexQuote = 4,
    IndexFull = 5,
};

struct DepthLevel {
    double bidPrice = 0.0;
    double askPrice = 0.0;
    double bidSize = 0.0;
    double askSize = 0.0;
    std::int32_t bidOrders = -1;
    std::int32_t askOrders = -1;
};

// One decoded quote packet. Only the fields relevant to `mode` are populated.
struct TickPacket {
    PacketMode mode = PacketMode::Unknown;
    std::uint32_t token = 0;
    Segment segment = Segment::Nse;
    bool index = false;

    // Epoch nanoseconds. Zero when the packet carries no timestamp.
    std::int64_t timestampNs = 0;
    bool hasLtp = false;
    double ltp = 0.0;

    double lastQuantity = 0.0;
    double averagePrice = 0.0;
    double volume = 0.0;
    double totalBuyQuantity = 0.0;
    double totalSellQuantity = 0.0;

    double open = 0.0;
    double high = 0.0;
    double low = 0.0;
    double previousClose = 0.0;

    double openInterest = 0.0;
    double oiDayHigh = 0.0;
    double oiDayLow = 0.0;

    std::array<DepthLevel, kMaxDepthLevels> depth{};
    std::size_t depthLevels = 0;
};

// Decodes one packet payload (the length-prefixed body, without the two-byte
// packet length). Returns false only when the payload is too short to be a
// Kite packet. Unknown lengths decode as PacketMode::Unknown so the caller can
// safely skip them.
[[nodiscard]] bool decodePacket(std::span<const std::byte> payload,
                                TickPacket& out) noexcept;

// Decodes a complete binary frame: a two-byte packet count followed by
// length-prefixed packets. `visitor` may return false to stop early. Returns
// false when the frame is malformed.
using PacketVisitor = bool (*)(void* context, const TickPacket& packet);
[[nodiscard]] bool decodeMessage(std::span<const std::byte> frame,
                                 PacketVisitor visitor,
                                 void* context) noexcept;

// Replaces both sides of a DepthBook from a full-mode packet. Missing levels
// stay missing; nothing is padded.
void applyDepth(common::DepthBook& book, const TickPacket& packet) noexcept;

// ---------------------------------------------------------------------------
// Subscribe control frames (JSON text)
// ---------------------------------------------------------------------------

[[nodiscard]] std::string subscribeMessage(std::span<const std::uint32_t> tokens,
                                           bool subscribe);
[[nodiscard]] std::string modeMessage(std::string_view mode,
                                      std::span<const std::uint32_t> tokens);
[[nodiscard]] std::string urlEncode(std::string_view text);

// ---------------------------------------------------------------------------
// Dates and resolutions
// ---------------------------------------------------------------------------

// Formats `ns` as an IST wall-clock string: "YYYY-MM-DD HH:MM:SS". This is the
// exact format Kite's historical `from`/`to` parameters expect.
[[nodiscard]] std::string formatDateTimeIst(std::int64_t ns);

// Formats the UTC calendar date of `ns`: "YYYY-MM-DD".
[[nodiscard]] std::string formatDateUtc(std::int64_t ns);

// Parses "YYYY-MM-DD" to midnight UTC nanoseconds. Returns 0 on failure.
[[nodiscard]] std::int64_t parseDateToNs(std::string_view yyyyMmDd) noexcept;

// Parses Kite REST quote timestamps ("YYYY-MM-DD HH:MM:SS", IST) to epoch ns.
[[nodiscard]] std::int64_t parseDateTimeIst(std::string_view text) noexcept;

// Parses Kite historical candle timestamps. Accepts "YYYY-MM-DDTHH:MM:SS+0530"
// (and "+05:30"), a trailing "Z", or a bare wall-clock string interpreted as
// IST. Returns 0 on failure.
[[nodiscard]] std::int64_t parseIsoTimestamp(std::string_view text) noexcept;

struct Resolution {
    bool intraday = true;
    std::string intervalName = "minute";
    std::int64_t sourceSeconds = 60;
    std::int64_t requestedSeconds = 60;
    bool native = true;
    // Kite's documented per-request caps minus a one-day safety margin.
    int maxDaysPerRequest = 59;
};

// Picks the best Kite interval for a chart timeframe. Returns nullopt for
// sub-minute requests. Non-native timeframes are re-bucketed by the adapter.
[[nodiscard]] std::optional<Resolution>
chooseResolution(std::int64_t requestedSeconds) noexcept;

// ---------------------------------------------------------------------------
// Instrument master
// ---------------------------------------------------------------------------

struct InstrumentRecord {
    vc::Instrument instrument;
    std::string exchange;       // NSE, NFO, BSE, BFO, MCX, CDS, BCD
    std::string segment;        // CSV segment, e.g. NSE, NFO-FUT, NFO-OPT, INDICES
    std::string instrumentType; // EQ, FUT, CE, PE
    std::string underlyingCode; // normalized underlying for derivatives
    std::int64_t expiryNs = 0;
    double strike = 0.0;
    vc::OptionRight right = vc::OptionRight::Call;
    bool isOption = false;
    bool isFuture = false;
    bool isIndex = false;
};

// Parses Kite's instrument-master CSV. Rows without a usable token or symbol
// are ignored. Returns false when no usable row was found.
[[nodiscard]] bool parseInstrumentCsv(std::string_view csv,
                                      std::vector<InstrumentRecord>& out);

// Normalizes an underlying name for option matching: upper-case, strips
// spaces and exchange prefixes, and applies the common index aliases.
[[nodiscard]] std::string underlyingCode(std::string_view symbol) noexcept;

// Compact strike rendering used to build canonical derivative symbols.
[[nodiscard]] std::string formatStrikeCompact(double strike);

// SHA-256 of `text` as lower-case hex. Used for the Kite session checksum
// (SHA-256 of api_key + request_token + api_secret).
[[nodiscard]] std::string sha256Hex(std::string_view text);

} // namespace vc::brokers::zerodha
