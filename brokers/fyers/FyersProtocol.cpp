#include "FyersProtocol.h"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <system_error>

namespace vc::brokers::fyers {

namespace {

using Bytes = std::span<const std::byte>;

struct Cursor {
    const std::byte* p = nullptr;
    const std::byte* end = nullptr;
};

[[nodiscard]] bool readVarint(Cursor& cursor, std::uint64_t& value) noexcept {
    value = 0;
    int shift = 0;
    while (cursor.p < cursor.end && shift <= 63) {
        const auto byte = static_cast<std::uint8_t>(*cursor.p++);
        value |= static_cast<std::uint64_t>(byte & 0x7fu) << shift;
        if ((byte & 0x80u) == 0) return true;
        shift += 7;
    }
    return false;
}

[[nodiscard]] bool readTag(Cursor& cursor, std::uint32_t& field,
                           std::uint32_t& wire) noexcept {
    std::uint64_t tag = 0;
    if (!readVarint(cursor, tag)) return false;
    field = static_cast<std::uint32_t>(tag >> 3u);
    wire = static_cast<std::uint32_t>(tag & 0x7u);
    return field != 0;
}

[[nodiscard]] bool readLengthDelimited(Cursor& cursor, Bytes& out) noexcept {
    std::uint64_t length = 0;
    if (!readVarint(cursor, length)) return false;
    if (length > static_cast<std::uint64_t>(cursor.end - cursor.p)) return false;
    out = Bytes(cursor.p, cursor.p + static_cast<std::ptrdiff_t>(length));
    cursor.p += static_cast<std::ptrdiff_t>(length);
    return true;
}

[[nodiscard]] bool skipField(Cursor& cursor, std::uint32_t wire) noexcept {
    switch (wire) {
    case 0: {
        std::uint64_t ignored = 0;
        return readVarint(cursor, ignored);
    }
    case 1:
        if (cursor.end - cursor.p < 8) return false;
        cursor.p += 8;
        return true;
    case 2: {
        Bytes ignored;
        return readLengthDelimited(cursor, ignored);
    }
    case 5:
        if (cursor.end - cursor.p < 4) return false;
        cursor.p += 4;
        return true;
    default:
        return false; // groups are not used by the Fyers schema
    }
}

// Reads a google.protobuf.*Value wrapper (message { field 1 = value }).
[[nodiscard]] bool readWrapperValue(Bytes payload, std::uint64_t& value) noexcept {
    // An empty wrapper is the canonical protobuf encoding of a present
    // google.protobuf.*Value whose scalar value is the default (zero).
    value = 0;
    Cursor inner{payload.data(), payload.data() + payload.size()};
    while (inner.p < inner.end) {
        std::uint32_t field = 0;
        std::uint32_t wire = 0;
        if (!readTag(inner, field, wire)) return false;
        if (field == 1 && wire == 0) {
            if (!readVarint(inner, value)) return false;
        } else if (!skipField(inner, wire)) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool readWrapper(Cursor& cursor, std::uint64_t& value) noexcept {
    Bytes payload;
    if (!readLengthDelimited(cursor, payload)) return false;
    return readWrapperValue(payload, value);
}

[[nodiscard]] bool readWrapperSigned(Cursor& cursor, std::int64_t& value) noexcept {
    std::uint64_t raw = 0;
    if (!readWrapper(cursor, raw)) return false;
    value = static_cast<std::int64_t>(raw);
    return true;
}

[[nodiscard]] bool parseMarketLevel(Bytes payload, LevelUpdate& level,
                                    bool& hasNumber) noexcept {
    level = LevelUpdate{};
    hasNumber = false;
    Cursor cursor{payload.data(), payload.data() + payload.size()};
    while (cursor.p < cursor.end) {
        std::uint32_t field = 0;
        std::uint32_t wire = 0;
        if (!readTag(cursor, field, wire)) return false;
        if (wire != 2) {
            if (!skipField(cursor, wire)) return false;
            continue;
        }
        std::uint64_t raw = 0;
        switch (field) {
        case 1:
            if (!readWrapperSigned(cursor, level.pricePaise)) return false;
            level.hasPrice = true;
            break;
        case 2:
            if (!readWrapper(cursor, raw)) return false;
            level.size = static_cast<std::uint32_t>(raw);
            level.hasSize = true;
            break;
        case 3:
            if (!readWrapper(cursor, raw)) return false;
            level.orders = static_cast<std::uint32_t>(raw);
            level.hasOrders = true;
            break;
        case 4:
            if (!readWrapper(cursor, raw)) return false;
            level.index = static_cast<std::uint32_t>(raw);
            hasNumber = true;
            break;
        default:
            if (!skipField(cursor, wire)) return false;
            break;
        }
    }
    return true;
}

[[nodiscard]] bool parseDepth(Bytes payload, DepthUpdate& depth) noexcept {
    depth = DepthUpdate{};
    Cursor cursor{payload.data(), payload.data() + payload.size()};
    while (cursor.p < cursor.end) {
        std::uint32_t field = 0;
        std::uint32_t wire = 0;
        if (!readTag(cursor, field, wire)) return false;
        if (wire == 2 && (field == 3 || field == 4)) {
            Bytes levelBytes;
            if (!readLengthDelimited(cursor, levelBytes)) return false;
            LevelUpdate level;
            bool hasNumber = false;
            if (!parseMarketLevel(levelBytes, level, hasNumber)) return false;
            if (!hasNumber || level.index >= kMaxDepthLevels) continue;
            auto& list = field == 3 ? depth.asks : depth.bids;
            auto& count = field == 3 ? depth.askCount : depth.bidCount;
            if (count < list.size()) list[count++] = level;
            continue;
        }
        if (wire != 2) {
            if (!skipField(cursor, wire)) return false;
            continue;
        }
        std::uint64_t raw = 0;
        switch (field) {
        case 1:
            if (!readWrapper(cursor, raw)) return false;
            depth.totalBuyQuantity = raw;
            depth.hasTotalBuyQuantity = true;
            break;
        case 2:
            if (!readWrapper(cursor, raw)) return false;
            depth.totalSellQuantity = raw;
            depth.hasTotalSellQuantity = true;
            break;
        default:
            if (!skipField(cursor, wire)) return false;
            break;
        }
    }
    return true;
}

[[nodiscard]] bool parseQuote(Bytes payload, QuoteUpdate& quote) noexcept {
    quote = QuoteUpdate{};
    Cursor cursor{payload.data(), payload.data() + payload.size()};
    while (cursor.p < cursor.end) {
        std::uint32_t field = 0;
        std::uint32_t wire = 0;
        if (!readTag(cursor, field, wire)) return false;
        if (wire != 2) {
            if (!skipField(cursor, wire)) return false;
            continue;
        }
        std::uint64_t raw = 0;
        switch (field) {
        case 1:
            if (!readWrapperSigned(cursor, quote.lastTradedPricePaise)) return false;
            quote.hasLastTradedPrice = true;
            break;
        case 2:
            if (!readWrapper(cursor, raw)) return false;
            quote.lastTradedTime = static_cast<std::uint32_t>(raw);
            quote.hasLastTradedTime = true;
            break;
        case 3:
            if (!readWrapper(cursor, raw)) return false;
            quote.lastTradedQuantity = static_cast<std::uint32_t>(raw);
            quote.hasLastTradedQuantity = true;
            break;
        case 4:
            if (!readWrapper(cursor, raw)) return false;
            quote.volumeTradedToday = raw;
            quote.hasVolumeTradedToday = true;
            break;
        case 5:
            if (!readWrapper(cursor, raw)) return false;
            quote.volumeDelta = raw;
            quote.hasVolumeDelta = true;
            break;
        case 6:
            if (!readWrapper(cursor, raw)) return false;
            quote.openInterest = raw;
            quote.hasOpenInterest = true;
            break;
        case 7:
            if (!readWrapperSigned(cursor, quote.ltpChangePaise)) return false;
            quote.hasLtpChange = true;
            break;
        default:
            if (!skipField(cursor, wire)) return false;
            break;
        }
    }
    return true;
}

[[nodiscard]] bool parseExtendedQuote(Bytes payload, std::int64_t& previousClosePaise,
                                      bool& hasPreviousClose) noexcept {
    Cursor cursor{payload.data(), payload.data() + payload.size()};
    while (cursor.p < cursor.end) {
        std::uint32_t field = 0;
        std::uint32_t wire = 0;
        if (!readTag(cursor, field, wire)) return false;
        if (wire != 2) {
            if (!skipField(cursor, wire)) return false;
            continue;
        }
        std::uint64_t raw = 0;
        switch (field) {
        case 2:
            if (!readWrapperSigned(cursor, previousClosePaise)) return false;
            hasPreviousClose = true;
            break;
        case 9:
            if (!readWrapper(cursor, raw)) return false;
            previousClosePaise = static_cast<std::int64_t>(raw);
            hasPreviousClose = true;
            break;
        default:
            if (!skipField(cursor, wire)) return false;
            break;
        }
    }
    return true;
}

[[nodiscard]] bool parseDailyQuote(Bytes payload, std::int64_t& previousClosePaise,
                                   bool& hasPreviousClose) noexcept {
    Cursor cursor{payload.data(), payload.data() + payload.size()};
    while (cursor.p < cursor.end) {
        std::uint32_t field = 0;
        std::uint32_t wire = 0;
        if (!readTag(cursor, field, wire)) return false;
        if (wire != 2) {
            if (!skipField(cursor, wire)) return false;
            continue;
        }
        if (field == 4) {
            if (!readWrapperSigned(cursor, previousClosePaise)) return false;
            hasPreviousClose = true;
        } else if (!skipField(cursor, wire)) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool parseMarketFeed(Bytes payload, Feed& feed) noexcept {
    feed = Feed{};
    Cursor cursor{payload.data(), payload.data() + payload.size()};
    while (cursor.p < cursor.end) {
        std::uint32_t field = 0;
        std::uint32_t wire = 0;
        if (!readTag(cursor, field, wire)) return false;
        if (wire == 2) {
            Bytes nested;
            if (!readLengthDelimited(cursor, nested)) return false;
            switch (field) {
            case 1:
                if (!parseQuote(nested, feed.quote)) return false;
                feed.hasQuote = true;
                break;
            case 2:
                if (!parseExtendedQuote(nested, feed.previousClosePaise,
                                        feed.hasPreviousClose)) return false;
                break;
            case 3:
                if (!parseDailyQuote(nested, feed.previousClosePaise,
                                     feed.hasPreviousClose)) return false;
                break;
            case 5:
                if (!parseDepth(nested, feed.depth)) return false;
                feed.hasDepth = true;
                break;
            case 6: {
                std::uint64_t value = 0;
                if (!readWrapperValue(nested, value)) return false;
                feed.feedTime = value;
                feed.hasFeedTime = true;
                break;
            }
            case 7: {
                std::uint64_t value = 0;
                if (!readWrapperValue(nested, value)) return false;
                feed.sendTime = value;
                feed.hasSendTime = true;
                break;
            }
            case 8:
                feed.token = std::string_view(reinterpret_cast<const char*>(nested.data()),
                                              nested.size());
                break;
            case 11:
                feed.ticker = std::string_view(reinterpret_cast<const char*>(nested.data()),
                                               nested.size());
                break;
            default:
                break; // ignore OHLCV/symdetail
            }
            continue;
        }
        if (wire == 0) {
            std::uint64_t raw = 0;
            if (!readVarint(cursor, raw)) return false;
            if (field == 9) feed.sequence = raw;
            else if (field == 10) feed.snapshot = raw != 0;
            continue;
        }
        if (!skipField(cursor, wire)) return false;
    }
    return true;
}

[[nodiscard]] bool parseMapEntry(Bytes payload, std::string_view& key,
                                 Feed& feed) noexcept {
    key = {};
    feed = Feed{};
    Cursor cursor{payload.data(), payload.data() + payload.size()};
    while (cursor.p < cursor.end) {
        std::uint32_t field = 0;
        std::uint32_t wire = 0;
        if (!readTag(cursor, field, wire)) return false;
        if (wire == 2 && (field == 1 || field == 2)) {
            Bytes nested;
            if (!readLengthDelimited(cursor, nested)) return false;
            if (field == 1) {
                key = std::string_view(reinterpret_cast<const char*>(nested.data()),
                                       nested.size());
                feed.mapKey = key;
            } else if (!parseMarketFeed(nested, feed)) {
                return false;
            }
            continue;
        }
        if (!skipField(cursor, wire)) return false;
    }
    return true;
}

[[nodiscard]] std::string_view trimField(std::string_view value) noexcept {
    while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) value.remove_prefix(1);
    while (!value.empty() && (value.back() == ' ' || value.back() == '\t' || value.back() == '\r'))
        value.remove_suffix(1);
    return value;
}

void splitCsvLine(std::string_view line, std::vector<std::string_view>& fields) {
    fields.clear();
    std::size_t index = 0;
    while (index <= line.size()) {
        std::string_view field;
        if (index == line.size()) {
            fields.push_back({});
            break;
        }
        if (line[index] == '"') {
            const std::size_t start = ++index;
            while (index < line.size()) {
                if (line[index] == '"') {
                    if (index + 1 < line.size() && line[index + 1] == '"') {
                        index += 2;
                        continue;
                    }
                    break;
                }
                ++index;
            }
            field = line.substr(start, index - start);
            if (index < line.size()) ++index; // closing quote
            while (index < line.size() && line[index] != ',') ++index;
        } else {
            const std::size_t start = index;
            while (index < line.size() && line[index] != ',') ++index;
            field = line.substr(start, index - start);
        }
        fields.push_back(trimField(field));
        if (index < line.size() && line[index] == ',') ++index;
        else if (index >= line.size()) break;
    }
}

[[nodiscard]] std::int64_t parseInteger(std::string_view value,
                                        std::int64_t fallback = 0) noexcept {
    value = trimField(value);
    if (value.empty()) return fallback;
    std::int64_t result = 0;
    const auto [ptr, error] = std::from_chars(value.data(), value.data() + value.size(), result);
    return error == std::errc{} && ptr == value.data() + value.size() ? result : fallback;
}

[[nodiscard]] double parseNumber(std::string_view value, double fallback = 0.0) noexcept {
    value = trimField(value);
    if (value.empty()) return fallback;
    char buffer[64];
    const std::size_t length = std::min(value.size(), sizeof(buffer) - 1);
    std::memcpy(buffer, value.data(), length);
    buffer[length] = '\0';
    char* end = nullptr;
    const double result = std::strtod(buffer, &end);
    return end != buffer && std::isfinite(result) ? result : fallback;
}

[[nodiscard]] bool endsWith(std::string_view text, std::string_view suffix) noexcept {
    return text.size() >= suffix.size() &&
           text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
}

void appendJsonEscaped(std::string& out, std::string_view text) {
    for (const char ch : text) {
        switch (ch) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (static_cast<unsigned char>(ch) < 0x20) {
                const char hex[] = "0123456789abcdef";
                out += "\\u00";
                out.push_back(hex[(static_cast<unsigned char>(ch) >> 4) & 0x0f]);
                out.push_back(hex[static_cast<unsigned char>(ch) & 0x0f]);
            } else {
                out.push_back(ch);
            }
            break;
        }
    }
}

[[nodiscard]] std::string upperAscii(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char ch : text) {
        out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(ch))));
    }
    return out;
}

} // namespace

// ---------------------------------------------------------------------------
// Protobuf decode
// ---------------------------------------------------------------------------

bool decodeSocketMessage(Bytes data, FeedVisitor visitor, void* context,
                         SocketMessageInfo& info) noexcept {
    info = SocketMessageInfo{};

    // First pass: metadata. Feeds are decoded in a second pass so a snapshot
    // flag that appears after the map is still applied to every feed.
    Cursor meta{data.data(), data.data() + data.size()};
    while (meta.p < meta.end) {
        std::uint32_t field = 0;
        std::uint32_t wire = 0;
        if (!readTag(meta, field, wire)) return false;
        if (field == 1 || field == 3 || field == 5) {
            if (wire != 0) return false;
            std::uint64_t raw = 0;
            if (!readVarint(meta, raw)) return false;
            if (field == 1) info.type = static_cast<std::uint32_t>(raw);
            else if (field == 3) info.snapshot = raw != 0;
            else info.error = raw != 0;
            continue;
        }
        if (field == 4) {
            if (wire != 2) return false;
            Bytes text;
            if (!readLengthDelimited(meta, text)) return false;
            info.message = std::string_view(reinterpret_cast<const char*>(text.data()),
                                            text.size());
            continue;
        }
        if (!skipField(meta, wire)) return false;
    }

    Cursor feeds{data.data(), data.data() + data.size()};
    while (feeds.p < feeds.end) {
        std::uint32_t field = 0;
        std::uint32_t wire = 0;
        if (!readTag(feeds, field, wire)) return false;
        if (field != 2) {
            if (!skipField(feeds, wire)) return false;
            continue;
        }
        if (wire != 2) return false;
        Bytes entry;
        if (!readLengthDelimited(feeds, entry)) return false;
        std::string_view key;
        Feed feed;
        if (!parseMapEntry(entry, key, feed)) return false;
        ++info.feedCount;
        if (visitor && !visitor(context, feed, info.snapshot || feed.snapshot)) return false;
    }
    return true;
}

void applyDepthUpdate(common::DepthBook& book, const DepthUpdate& update,
                      bool snapshot) noexcept {
    if (snapshot) book.clear();
    std::array<common::DepthBook::PartialLevel, kMaxDepthLevels> levels{};

    const auto convert = [](const LevelUpdate& source) {
        common::DepthBook::PartialLevel target;
        target.index = source.index;
        target.hasPrice = source.hasPrice;
        target.hasSize = source.hasSize;
        target.hasOrders = source.hasOrders;
        target.price = paiseToRupees(source.pricePaise);
        target.size = static_cast<double>(source.size);
        target.orders = source.hasOrders ? static_cast<std::int32_t>(source.orders) : -1;
        return target;
    };

    if (update.askCount > 0) {
        for (std::size_t i = 0; i < update.askCount; ++i) levels[i] = convert(update.asks[i]);
        book.applyIndexed(common::DepthBook::Side::Ask, kMaxDepthLevels,
                          std::span<const common::DepthBook::PartialLevel>(
                              levels.data(), update.askCount));
    }
    if (update.bidCount > 0) {
        for (std::size_t i = 0; i < update.bidCount; ++i) levels[i] = convert(update.bids[i]);
        book.applyIndexed(common::DepthBook::Side::Bid, kMaxDepthLevels,
                          std::span<const common::DepthBook::PartialLevel>(
                              levels.data(), update.bidCount));
    }
}

std::int64_t tbtTimeToNs(std::uint64_t value) noexcept {
    if (value == 0) return 0;
    constexpr std::uint64_t kSecondsCeiling = 100'000'000'000ull;       // 1e11
    constexpr std::uint64_t kMillisecondsCeiling = 100'000'000'000'000ull; // 1e14
    if (value < kSecondsCeiling)
        return static_cast<std::int64_t>(value) * 1'000'000'000ll;
    if (value < kMillisecondsCeiling)
        return static_cast<std::int64_t>(value) * 1'000'000ll;
    if (value < kMillisecondsCeiling * 1000ull)
        return static_cast<std::int64_t>(value) * 1'000ll;
    return static_cast<std::int64_t>(value);
}

// ---------------------------------------------------------------------------
// Symbols
// ---------------------------------------------------------------------------

std::string fyersTicker(std::string_view symbol, std::string_view exchange) noexcept {
    if (symbol.find(':') != std::string_view::npos) return std::string(symbol);
    const std::string canonical = upperAscii(exchange);
    std::string_view prefix = "NSE";
    if (canonical == "BSE" || canonical == "BFO") prefix = "BSE";
    else if (canonical == "MCX" || canonical == "MCX_FO") prefix = "MCX";
    std::string out;
    out.reserve(prefix.size() + 1 + symbol.size());
    out.append(prefix.data(), prefix.size());
    out.push_back(':');
    out.append(symbol.data(), symbol.size());
    return out;
}

std::string underlyingCode(std::string_view symbolOrTicker) {
    std::string_view text = symbolOrTicker;
    if (const auto colon = text.find(':'); colon != std::string_view::npos)
        text.remove_prefix(colon + 1);
    std::string code;
    code.reserve(text.size());
    for (const char ch : text) {
        if (ch == ' ' || ch == '\t') continue;
        code.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(ch))));
    }
    constexpr std::string_view suffixes[] = {"-EQ", "-BE", "-BZ", "-SM", "-ST", "-INDEX"};
    for (const auto suffix : suffixes) {
        if (code.size() > suffix.size() && endsWith(code, suffix)) {
            code.resize(code.size() - suffix.size());
            break;
        }
    }
    if (endsWith(code, "-FUT")) code.resize(code.size() - 4);
    if (code == "NIFTY50" || code == "NIFTY50INDEX") return "NIFTY";
    if (code == "NIFTYBANK" || code == "BANKNIFTYINDEX") return "BANKNIFTY";
    return code;
}

std::string fyersUnderlyingTicker(const vc::Instrument& underlying) {
    if (underlying.symbol.find(':') != std::string::npos) return underlying.symbol;
    const std::string code = underlyingCode(underlying.symbol);
    if (code == "NIFTY") return "NSE:NIFTY50-INDEX";
    if (code == "BANKNIFTY") return "NSE:NIFTYBANK-INDEX";
    if (code == "FINNIFTY") return "NSE:FINNIFTY-INDEX";
    if (code == "MIDCPNIFTY") return "NSE:MIDCPNIFTY-INDEX";
    if (code == "NIFTYNXT50") return "NSE:NIFTYNXT50-INDEX";
    if (endsWith(underlying.symbol, "-INDEX")) return fyersTicker(underlying.symbol, "NSE");
    return fyersTicker(underlying.symbol, "NSE") + "-EQ";
}

// ---------------------------------------------------------------------------
// Resolutions
// ---------------------------------------------------------------------------

std::optional<ResolutionChoice> chooseResolution(std::int64_t requestedSeconds) noexcept {
    if (requestedSeconds <= 0 || requestedSeconds > 2'592'000) return std::nullopt;
    for (const auto& resolution : kResolutions) {
        if (resolution.seconds == requestedSeconds)
            return ResolutionChoice{resolution, true, requestedSeconds};
    }
    const Resolution* best = nullptr;
    for (const auto& resolution : kResolutions) {
        if (resolution.seconds > requestedSeconds) continue;
        if (best == nullptr || resolution.seconds > best->seconds) best = &resolution;
    }
    if (best == nullptr) return std::nullopt;
    return ResolutionChoice{*best, false, requestedSeconds};
}

// ---------------------------------------------------------------------------
// Symbol master CSV
// ---------------------------------------------------------------------------

bool parseSymbolMasterCsv(std::string_view csv, bool foSegment,
                          std::vector<SymbolRecord>& out, std::string_view segmentExchange) {
    std::vector<std::string_view> fields;
    fields.reserve(24);
    bool parsedAny = false;
    std::size_t begin = 0;
    while (begin <= csv.size()) {
        const std::size_t end = csv.find('\n', begin);
        const std::string_view line = end == std::string_view::npos
            ? csv.substr(begin) : csv.substr(begin, end - begin);
        begin = end == std::string_view::npos ? csv.size() + 1 : end + 1;
        if (trimField(line).empty()) continue;
        splitCsvLine(line, fields);
        if (fields.size() < 17) continue;

        const std::string_view token = trimField(fields[0]);
        const std::string_view description = trimField(fields[1]);
        const int type = static_cast<int>(parseInteger(fields[2], -1));
        const double lotSize = parseNumber(fields[3], 1.0);
        const std::string_view tickerText = trimField(fields[9]);
        if (token.empty() || tickerText.empty()) continue;

        const std::string ticker = upperAscii(tickerText);
        const std::string_view underlyingText = fields[13];
        const double strike = parseNumber(fields[15], 0.0);
        const std::string rightText = upperAscii(trimField(fields[16]));
        const std::int64_t expirySeconds = parseInteger(fields[8], 0);

        const bool optionBySuffix = endsWith(ticker, "CE") || endsWith(ticker, "PE");
        const bool option = type == 14 || rightText == "CE" || rightText == "PE" || optionBySuffix;
        const bool future = !option && (type >= 11 || endsWith(ticker, "FUT"));
        if (!foSegment && (option || future)) continue;

        SymbolRecord record;
        record.isOption = option;
        record.isFuture = future;
        record.isIndex = type == 10 || ticker.find("-INDEX") != std::string::npos;
        record.instrument.id.assign(token.data(), token.size());
        record.instrument.name.assign(description.data(), description.size());
        record.instrument.symbol = ticker;
        record.instrument.exchange = segmentExchange.empty()
            ? (option || future ? "NFO" : "NSE") : std::string(segmentExchange);
        record.instrument.supportsOptions = option;
        record.instrument.isIndex = record.isIndex;
        record.instrument.contractMultiplier = lotSize > 0.0 ? lotSize : 1.0;
        record.expiryNs = expirySeconds > 0 ? expirySeconds * 1'000'000'000ll : 0;
        record.strike = strike > 0.0 ? strike : 0.0;
        record.right = rightText == "PE" ? vc::OptionRight::Put : vc::OptionRight::Call;
        record.underlyingCode = underlyingCode(underlyingText);
        if (record.underlyingCode.empty() && option) {
            // Fall back to the contract ticker when the master omits column 13.
            record.underlyingCode = underlyingCode(ticker);
        }
        if (option && (record.strike <= 0.0 || record.expiryNs <= 0)) continue;

        out.push_back(std::move(record));
        parsedAny = true;
    }
    return parsedAny;
}

// ---------------------------------------------------------------------------
// Subscribe control frames
// ---------------------------------------------------------------------------

std::string subscribeMessage(std::string_view ticker, std::string_view channel,
                             bool subscribe, std::string_view mode) {
    std::string out;
    out.reserve(ticker.size() + channel.size() + mode.size() + 64);
    out += "{\"type\":1,\"data\":{\"subs\":";
    out += subscribe ? "1" : "-1";
    out += ",\"symbols\":[\"";
    appendJsonEscaped(out, ticker);
    out += "\"],\"mode\":\"";
    appendJsonEscaped(out, mode);
    out += "\",\"channel\":\"";
    appendJsonEscaped(out, channel);
    out += "\"}}";
    return out;
}

std::string resumeChannelsMessage(std::span<const std::string_view> resumeChannels) {
    std::string out = "{\"type\":2,\"data\":{\"resumeChannels\":[";
    for (std::size_t i = 0; i < resumeChannels.size(); ++i) {
        if (i != 0) out.push_back(',');
        out.push_back('"');
        appendJsonEscaped(out, resumeChannels[i]);
        out.push_back('"');
    }
    out += "],\"pauseChannels\":[]}}";
    return out;
}

} // namespace vc::brokers::fyers
