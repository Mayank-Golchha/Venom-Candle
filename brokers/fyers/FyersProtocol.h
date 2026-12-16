// Fyers v3 protocol translation.
//
// Two independent wire formats live behind the Fyers TBT socket:
//   * JSON subscribe/unsubscribe/resume control frames (plain text), and
//   * protobuf market-data frames described by the official
//     https://public.fyers.in/tbtproto/1.0.0/msg.proto schema.
//
// The protobuf decoder below is hand-written and wire-compatible with that
// schema. It does not require generated code or a protobuf runtime and writes
// into fixed-size caller storage, so a steady-state depth packet allocates
// nothing in the adapter. Everything here is pure: no sockets, no threads and
// no vendor session state.
//
// Nothing in this header redefines a `vc` type. Prices in the wire format are
// paise; helpers convert them to the rupee values used by `vc::Tick` and
// `vc::MarketDepthLevel`.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "brokers/common/DepthBook.h"
#include "data/Instrument.h"
#include "data/MarketDepth.h"
#include "data/OptionChain.h"

namespace vc::brokers::fyers {

// ---------------------------------------------------------------------------
// Protobuf market data
// ---------------------------------------------------------------------------

inline constexpr std::size_t kMaxDepthLevels = 50;
inline constexpr std::size_t kMaxWireNesting = 8;

// One MarketLevel entry. Only the members present on the wire are flagged.
struct LevelUpdate {
    std::uint32_t index = 0;
    bool hasPrice = false;
    bool hasSize = false;
    bool hasOrders = false;
    std::int64_t pricePaise = 0;
    std::uint32_t size = 0;
    std::uint32_t orders = 0;
};

struct DepthUpdate {
    bool hasTotalBuyQuantity = false;
    bool hasTotalSellQuantity = false;
    std::uint64_t totalBuyQuantity = 0;
    std::uint64_t totalSellQuantity = 0;
    std::array<LevelUpdate, kMaxDepthLevels> asks{};
    std::array<LevelUpdate, kMaxDepthLevels> bids{};
    std::size_t askCount = 0;
    std::size_t bidCount = 0;

    [[nodiscard]] bool empty() const noexcept { return askCount == 0 && bidCount == 0; }
};

struct QuoteUpdate {
    bool hasLastTradedPrice = false;
    bool hasLastTradedTime = false;
    bool hasLastTradedQuantity = false;
    bool hasVolumeTradedToday = false;
    bool hasVolumeDelta = false;
    bool hasOpenInterest = false;
    bool hasLtpChange = false;
    std::int64_t lastTradedPricePaise = 0;
    std::uint32_t lastTradedTime = 0;
    std::uint32_t lastTradedQuantity = 0;
    std::uint64_t volumeTradedToday = 0;
    std::uint64_t volumeDelta = 0;
    std::uint64_t openInterest = 0;
    std::int64_t ltpChangePaise = 0;
};

// One entry of SocketMessage.feeds. String views point into the decoded frame
// and are valid only for the duration of the visitor callback.
struct Feed {
    std::string_view mapKey;
    std::string_view token;
    std::string_view ticker;
    bool snapshot = false;
    bool hasFeedTime = false;
    bool hasSendTime = false;
    std::uint64_t feedTime = 0;
    std::uint64_t sendTime = 0;
    std::uint64_t sequence = 0;
    bool hasDepth = false;
    DepthUpdate depth;
    bool hasQuote = false;
    QuoteUpdate quote;
    // Optional previous-session close from ExtendedQuote/DailyQuote, in paise.
    bool hasPreviousClose = false;
    std::int64_t previousClosePaise = 0;
};

struct SocketMessageInfo {
    std::uint32_t type = 0;
    bool snapshot = false;
    bool error = false;
    std::string_view message;
    std::size_t feedCount = 0;
};

// Visitor return value: true continues decoding, false aborts. `snapshot` is
// true when either the socket message or the individual feed is a snapshot.
using FeedVisitor = bool (*)(void* context, const Feed& feed, bool snapshot);

// Decodes one protobuf SocketMessage. Returns false for malformed frames.
// Unknown fields are skipped. The decoder never allocates.
[[nodiscard]] bool decodeSocketMessage(std::span<const std::byte> data,
                                       FeedVisitor visitor, void* context,
                                       SocketMessageInfo& info) noexcept;

// Converts a decoded depth packet to vc::MarketDepthLevel rows via a DepthBook.
// A snapshot clears the book first; a diff applies only supplied fields.
void applyDepthUpdate(common::DepthBook& book, const DepthUpdate& update,
                      bool snapshot) noexcept;

// Fyers prices are integer paise.
[[nodiscard]] inline double paiseToRupees(std::int64_t paise) noexcept {
    return static_cast<double>(paise) / 100.0;
}

// feed_time/send_time are Unix epoch values. Fyers currently sends seconds;
// accept milliseconds/microseconds too so a server-side unit change cannot
// silently corrupt chart timestamps.
[[nodiscard]] std::int64_t tbtTimeToNs(std::uint64_t value) noexcept;

// ---------------------------------------------------------------------------
// Symbols
// ---------------------------------------------------------------------------

// Returns a Fyers ticker ("NSE:SBIN-EQ"). A symbol that already contains ':'
// is returned unchanged. Otherwise the exchange is mapped to the Fyers prefix
// (NSE/NFO/NSE_FO -> NSE, BSE/BFO -> BSE, MCX -> MCX).
[[nodiscard]] std::string fyersTicker(std::string_view symbol,
                                      std::string_view exchange) noexcept;

// Underlying code used to match option contracts to the chart instrument.
// Strips the exchange prefix, "-EQ"/"-INDEX" suffixes and spaces, then applies
// the NSE index aliases (NIFTY50 -> NIFTY, NIFTYBANK -> BANKNIFTY).
[[nodiscard]] std::string underlyingCode(std::string_view symbolOrTicker);

// Fyers option-chain endpoint expects an underlying cash/index ticker, not an
// option contract. Adds the NSE "-EQ" suffix when a bare stock symbol is given.
[[nodiscard]] std::string fyersUnderlyingTicker(const vc::Instrument& underlying);

// ---------------------------------------------------------------------------
// Historical resolutions
// ---------------------------------------------------------------------------

struct Resolution {
    const char* name;
    std::int64_t seconds;
    int maxDaysPerRequest;
    bool intraday;
};

inline constexpr std::array<Resolution, 19> kResolutions{{
    {"5S", 5, 30, true},
    {"10S", 10, 30, true},
    {"15S", 15, 30, true},
    {"30S", 30, 30, true},
    {"45S", 45, 30, true},
    {"1", 60, 100, true},
    {"2", 120, 100, true},
    {"3", 180, 100, true},
    {"5", 300, 100, true},
    {"10", 600, 100, true},
    {"15", 900, 100, true},
    {"20", 1200, 100, true},
    {"30", 1800, 100, true},
    {"60", 3600, 100, true},
    {"120", 7200, 100, true},
    {"240", 14400, 100, true},
    {"1D", 86400, 366, false},
    {"1W", 604800, 366, false},
    {"1M", 2592000, 366, false},
}};

struct ResolutionChoice {
    Resolution resolution{};
    bool native = true;
    std::int64_t requestedSeconds = 60;
};

// Picks the best Fyers resolution for a chart timeframe. Returns nullopt when
// the request is finer than 5 seconds or longer than one month.
[[nodiscard]] std::optional<ResolutionChoice>
chooseResolution(std::int64_t requestedSeconds) noexcept;

// ---------------------------------------------------------------------------
// Symbol master CSV
// ---------------------------------------------------------------------------

struct SymbolRecord {
    vc::Instrument instrument;
    std::int64_t expiryNs = 0;
    double strike = 0.0;
    vc::OptionRight right = vc::OptionRight::Call;
    bool isOption = false;
    bool isFuture = false;
    bool isIndex = false;
    std::string underlyingCode;
};

// Parses the headerless public.fyers.in NSE_CM.csv/NSE_FO.csv format. The
// caller chooses the segment; option metadata is only present in NSE_FO.csv.
// Returns false when no usable row was found.
[[nodiscard]] bool parseSymbolMasterCsv(std::string_view csv, bool foSegment,
                                        std::vector<SymbolRecord>& out);

// ---------------------------------------------------------------------------
// Subscribe control frames (JSON text)
// ---------------------------------------------------------------------------

[[nodiscard]] std::string subscribeMessage(std::string_view ticker,
                                           std::string_view channel = "1",
                                           bool subscribe = true,
                                           std::string_view mode = "depth");

[[nodiscard]] std::string resumeChannelsMessage(
    std::span<const std::string_view> resumeChannels);

} // namespace vc::brokers::fyers
