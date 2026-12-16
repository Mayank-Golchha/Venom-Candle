// DhanHQ v2 protocol translation.
//
// Everything in this file is pure: no sockets, no threads and no vendor
// session state. It contains the pieces that are worth testing in isolation:
//
//   * the little-endian binary market-feed decoder (Ticker/Quote/Full/OI/
//     PrevClose/MarketStatus/Disconnect packets),
//   * exchange-segment <-> enum mapping,
//   * the JSON subscribe/unsubscribe control frames,
//   * date helpers (Dhan's data APIs use IST calendar dates),
//   * history resolution selection, and
//   * the detailed instrument-master CSV parser.
//
// Nothing here redefines a `vc` type. Prices on the Dhan feed are already
// rupees (float32); history timestamps are epoch seconds.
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

namespace vc::brokers::dhan {

// Dhan's standard market feed publishes five real depth levels per side.
inline constexpr std::size_t kMaxDepthLevels = 5;

// Maximum instruments accepted in a single WebSocket request message.
inline constexpr std::size_t kMaxInstrumentsPerMessage = 100;

// ---------------------------------------------------------------------------
// Exchange segments
// ---------------------------------------------------------------------------

enum class Segment : std::uint8_t {
    IdxI = 0,
    NseEq = 1,
    NseFno = 2,
    NseCurrency = 3,
    BseEq = 4,
    McxComm = 5,
    BseCurrency = 7,
    BseFno = 8,
};

// Accepts canonical segment names ("NSE_EQ") and common exchange aliases
// ("NSE", "NFO", "BSE", "BFO", "MCX").
[[nodiscard]] std::optional<Segment> parseSegment(std::string_view name) noexcept;

// Canonical Dhan segment name, e.g. "NSE_FNO".
[[nodiscard]] std::string_view segmentName(Segment segment) noexcept;

// Maps the numeric segment carried by the binary feed.
[[nodiscard]] std::optional<Segment> segmentFromCode(std::uint8_t code) noexcept;

// ---------------------------------------------------------------------------
// Binary market feed
// ---------------------------------------------------------------------------

struct DepthLevel {
    double bidPrice = 0.0;
    double askPrice = 0.0;
    double bidSize = 0.0;
    double askSize = 0.0;
    std::int32_t bidOrders = -1;
    std::int32_t askOrders = -1;
};

// One decoded feed packet. Only the fields relevant to `code` are populated.
struct FeedPacket {
    std::uint8_t code = 0;
    std::uint16_t length = 0; // header message length, whole packet
    std::uint8_t segmentCode = 0;
    std::int32_t securityId = 0;

    // Ticker (2) / PrevClose (6)
    double ltp = 0.0;
    std::int64_t lastTradeTime = 0; // epoch seconds
    double previousClose = 0.0;
    std::int32_t previousOpenInterest = 0;

    // Quote (4) / Full (8)
    std::uint16_t lastTradeQuantity = 0;
    double averagePrice = 0.0;
    std::int32_t volume = 0;
    std::int32_t totalSellQuantity = 0;
    std::int32_t totalBuyQuantity = 0;

    // Full (8) / OI (5)
    std::int32_t openInterest = 0;
    std::int32_t oiDayHigh = 0;
    std::int32_t oiDayLow = 0;

    // Quote (4) / Full (8) day snapshot. `close` is only sent post-close.
    double open = 0.0;
    double close = 0.0;
    double high = 0.0;
    double low = 0.0;

    // Full (8) / 5-level depth (3)
    std::array<DepthLevel, kMaxDepthLevels> depth{};
    std::size_t depthLevels = 0;

    // Market status (7) / disconnect (50)
    std::int32_t marketStatus = 0;
    std::uint16_t disconnectCode = 0;
};

// Decodes one packet from the front of `data`. Returns false only when the
// buffer is too short for the packet type. Unknown packet types decode as a
// header-only packet so the caller can skip them by their declared length.
[[nodiscard]] bool decodePacket(std::span<const std::byte> data,
                                FeedPacket& out) noexcept;

// Decodes one or more concatenated packets. `visitor` may return false to stop
// early. Returns false when a malformed packet was encountered.
using PacketVisitor = bool (*)(void* context, const FeedPacket& packet);
[[nodiscard]] bool decodePackets(std::span<const std::byte> data,
                                 PacketVisitor visitor,
                                 void* context) noexcept;

// Replaces a DepthBook from the five-level snapshot in `packet`.
void applyDepth(common::DepthBook& book, const FeedPacket& packet) noexcept;

// Dhan feed timestamps are Unix epoch seconds.
[[nodiscard]] inline std::int64_t epochSecondsToNs(std::int64_t seconds) noexcept {
    return seconds > 0 ? seconds * 1'000'000'000ll : 0;
}

// ---------------------------------------------------------------------------
// Subscribe control frames (JSON text, Dhan v2)
// ---------------------------------------------------------------------------

// Request codes: Full = 21 (subscribe) / 22 (unsubscribe).
[[nodiscard]] std::string subscribeMessage(
    std::span<const std::pair<Segment, std::string>> instruments,
    bool subscribe,
    bool full = true);

[[nodiscard]] std::string disconnectMessage();

// Percent-encodes a query-string value (used for the WebSocket URL token).
[[nodiscard]] std::string urlEncode(std::string_view text);

// Full-depth WebSocket (request code 23) packets carry bid and ask sides as
// separate binary messages. The number of rows is capped by the caller's
// selected level count (20 or 200).
struct FullDepthUpdate {
    std::uint8_t code = 0; // 41 bid, 51 ask, 50 disconnect
    std::uint8_t segmentCode = 0;
    std::int32_t securityId = 0;
    std::uint32_t errorCode = 0;
    std::vector<common::DepthBook::Level> levels;
};

[[nodiscard]] bool decodeFullDepthFrame(std::span<const std::byte> data,
                                         std::size_t maxLevels,
                                         std::vector<FullDepthUpdate>& out);
[[nodiscard]] std::string fullDepthSubscribeMessage(
    std::span<const std::pair<Segment, std::string>> instruments,
    std::size_t depthLevels);

// ---------------------------------------------------------------------------
// Dates and resolutions
// ---------------------------------------------------------------------------

// Formats `ns` as a calendar date in IST (UTC+05:30): "YYYY-MM-DD". Dhan's
// history endpoints interpret date-only ranges in IST.
[[nodiscard]] std::string formatDateIst(std::int64_t ns);

// Formats the UTC calendar date of `ns`: "YYYY-MM-DD". Used for expiries,
// which are stored as midnight UTC.
[[nodiscard]] std::string formatDateUtc(std::int64_t ns);

// Parses "YYYY-MM-DD" to midnight UTC nanoseconds. Returns 0 on failure.
[[nodiscard]] std::int64_t parseDateToNs(std::string_view yyyyMmDd) noexcept;

// Parses Dhan's "DD/MM/YYYY HH:MM:SS" REST quote timestamp (IST) to epoch ns.
// Returns 0 on failure.
[[nodiscard]] std::int64_t parseDateTimeIst(std::string_view text) noexcept;

struct Resolution {
    bool intraday = true;
    int intervalMinutes = 0; // 0 -> daily endpoint
    std::int64_t sourceSeconds = 60;
    std::int64_t requestedSeconds = 60;
    bool native = true;
    int maxDaysPerRequest = 89;
};

// Picks the best Dhan endpoint/interval for a chart timeframe. Returns nullopt
// for sub-minute requests (Dhan has no sub-minute candles).
[[nodiscard]] std::optional<Resolution>
chooseResolution(std::int64_t requestedSeconds) noexcept;

// ---------------------------------------------------------------------------
// Instrument master
// ---------------------------------------------------------------------------

struct InstrumentRecord {
    vc::Instrument instrument;
    Segment segment = Segment::NseEq;
    std::string instrumentType; // INDEX, EQUITY, OPTIDX, FUTSTK, ...
    std::string underlyingCode;
    std::int64_t expiryNs = 0;
    double strike = 0.0;
    vc::OptionRight right = vc::OptionRight::Call;
    bool isOption = false;
    bool isFuture = false;
    bool isIndex = false;
};

// Parses the Dhan detailed instrument master CSV. Rows outside the supported
// segments are ignored. Returns false when no usable row was found.
[[nodiscard]] bool parseInstrumentCsv(std::string_view csv,
                                      std::vector<InstrumentRecord>& out);

// Normalizes an underlying symbol for option matching: upper-case, strips
// spaces, exchange prefixes and "-EQ"/"-INDEX" suffixes, and applies the common
// index aliases (NIFTY50 -> NIFTY, NIFTY BANK -> BANKNIFTY).
[[nodiscard]] std::string underlyingCode(std::string_view symbol) noexcept;

// Wire key used by the feed: "<segment code>:<security id>".
[[nodiscard]] std::string wireKey(Segment segment, std::string_view securityId);

// Compact strike rendering used to build canonical derivative symbols.
[[nodiscard]] std::string formatStrikeCompact(double strike);

} // namespace vc::brokers::dhan
