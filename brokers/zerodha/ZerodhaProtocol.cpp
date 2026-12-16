#include "ZerodhaProtocol.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <limits>
#include <system_error>

#include <openssl/evp.h>

namespace vc::brokers::zerodha {

namespace {

constexpr std::int64_t kSecondsPerDay = 86'400ll;
constexpr std::int64_t kNanosecondsPerSecond = 1'000'000'000ll;
constexpr std::int64_t kIstOffsetSeconds = 19'800ll; // UTC+05:30

[[nodiscard]] std::uint16_t readU16(const std::byte* p) noexcept {
    return static_cast<std::uint16_t>(static_cast<std::uint8_t>(p[0]) << 8u) |
           static_cast<std::uint16_t>(static_cast<std::uint8_t>(p[1]));
}

[[nodiscard]] std::uint32_t readU32(const std::byte* p) noexcept {
    return (static_cast<std::uint32_t>(static_cast<std::uint8_t>(p[0])) << 24u) |
           (static_cast<std::uint32_t>(static_cast<std::uint8_t>(p[1])) << 16u) |
           (static_cast<std::uint32_t>(static_cast<std::uint8_t>(p[2])) << 8u) |
           static_cast<std::uint32_t>(static_cast<std::uint8_t>(p[3]));
}

[[nodiscard]] std::int32_t readI32(const std::byte* p) noexcept {
    return static_cast<std::int32_t>(readU32(p));
}

[[nodiscard]] double finiteOrZero(double value) noexcept {
    return std::isfinite(value) ? value : 0.0;
}

[[nodiscard]] std::string upperAscii(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const unsigned char ch : text)
        out.push_back(static_cast<char>(std::toupper(ch)));
    return out;
}

[[nodiscard]] std::string_view trimField(std::string_view value) noexcept {
    while (!value.empty() &&
           (value.front() == ' ' || value.front() == '\t' || value.front() == '\r'))
        value.remove_prefix(1);
    while (!value.empty() &&
           (value.back() == ' ' || value.back() == '\t' || value.back() == '\r'))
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

[[nodiscard]] bool allDigits(std::string_view text) noexcept {
    if (text.empty()) return false;
    for (const unsigned char ch : text) {
        if (!std::isdigit(ch)) return false;
    }
    return true;
}

[[nodiscard]] bool contains(std::string_view haystack, std::string_view needle) noexcept {
    return haystack.find(needle) != std::string_view::npos;
}

[[nodiscard]] bool startsWith(std::string_view text, std::string_view prefix) noexcept {
    return text.size() >= prefix.size() && text.compare(0, prefix.size(), prefix) == 0;
}

// Howard Hinnant's civil-date algorithms (days since 1970-01-01).
[[nodiscard]] std::int64_t daysFromCivil(std::int64_t year, unsigned month,
                                        unsigned day) noexcept {
    year -= month <= 2;
    const std::int64_t era = (year >= 0 ? year : year - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(year - era * 400);
    const unsigned mp = month > 2u ? month - 3u : month + 9u;
    const unsigned doy = (153u * mp + 2u) / 5u + day - 1u;
    const unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    return era * 146'097ll + static_cast<std::int64_t>(doe) - 719'468ll;
}

void civilFromDays(std::int64_t days, std::int64_t& year, unsigned& month,
                   unsigned& day) noexcept {
    days += 719'468ll;
    const std::int64_t era = (days >= 0 ? days : days - 146'096) / 146'097;
    const unsigned doe = static_cast<unsigned>(days - era * 146'097);
    const unsigned yoe =
        (doe - doe / 1'460u + doe / 36'524u - doe / 146'096u) / 365u;
    year = static_cast<std::int64_t>(yoe) + era * 400;
    const unsigned doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
    const unsigned mp = (5u * doy + 2u) / 153u;
    day = doy - (153u * mp + 2u) / 5u + 1u;
    month = mp < 10u ? mp + 3u : mp - 9u;
    if (month <= 2u) ++year;
}

[[nodiscard]] std::int64_t floorDiv(std::int64_t value, std::int64_t divisor) noexcept {
    std::int64_t quotient = value / divisor;
    if ((value % divisor != 0) && ((value < 0) != (divisor < 0))) --quotient;
    return quotient;
}

[[nodiscard]] std::int64_t dateDaysFromNs(std::int64_t ns,
                                          std::int64_t offsetSeconds) noexcept {
    const std::int64_t seconds = floorDiv(ns, kNanosecondsPerSecond) + offsetSeconds;
    return floorDiv(seconds, kSecondsPerDay);
}

[[nodiscard]] std::string formatDateDays(std::int64_t days) {
    std::int64_t year = 1970;
    unsigned month = 1;
    unsigned day = 1;
    civilFromDays(days, year, month, day);
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "%04lld-%02u-%02u",
                  static_cast<long long>(year), month, day);
    return buffer;
}

[[nodiscard]] std::optional<std::int64_t> parseYmd(std::string_view text) noexcept {
    text = trimField(text);
    if (text.size() != 10 || text[4] != '-' || text[7] != '-') return std::nullopt;
    const auto parsePart = [](std::string_view part, int& out) noexcept {
        int value = 0;
        const auto [ptr, error] =
            std::from_chars(part.data(), part.data() + part.size(), value);
        if (error != std::errc{} || ptr != part.data() + part.size()) return false;
        out = value;
        return true;
    };
    int year = 0;
    int month = 0;
    int day = 0;
    if (!parsePart(text.substr(0, 4), year) || !parsePart(text.substr(5, 2), month) ||
        !parsePart(text.substr(8, 2), day))
        return std::nullopt;
    if (year < 1900 || year > 2200 || month < 1 || month > 12 || day < 1 || day > 31)
        return std::nullopt;
    const std::int64_t days =
        daysFromCivil(year, static_cast<unsigned>(month), static_cast<unsigned>(day));
    // Round-trip validation rejects impossible dates (for example 2026-02-31).
    std::int64_t checkYear = 0;
    unsigned checkMonth = 0;
    unsigned checkDay = 0;
    civilFromDays(days, checkYear, checkMonth, checkDay);
    if (checkYear != year || checkMonth != static_cast<unsigned>(month) ||
        checkDay != static_cast<unsigned>(day))
        return std::nullopt;
    return days;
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

[[nodiscard]] std::string inferUnderlying(std::string_view symbol,
                                          std::string_view name) {
    if (!trimField(name).empty()) return underlyingCode(name);
    return underlyingCode(symbol);
}

} // namespace

// ---------------------------------------------------------------------------
// Exchange segments
// ---------------------------------------------------------------------------

std::optional<Segment> parseSegment(std::string_view name) noexcept {
    std::string upper = upperAscii(trimField(name));
    upper.erase(std::remove(upper.begin(), upper.end(), ' '), upper.end());

    if (upper == "INDICES" || upper == "INDEX" || upper == "IDX" || upper == "IDX_I")
        return Segment::Indices;
    if (upper == "NSE" || upper == "NSE_EQ" || upper == "NSECM" ||
        upper == "NSE_CM" || upper == "NSE_CASH" || upper == "NSE_EQ_CASH")
        return Segment::Nse;
    if (upper == "NFO" || upper == "NSE_FNO" || upper == "NSEFO" ||
        upper == "NSE_FO" || startsWith(upper, "NFO-") ||
        startsWith(upper, "NFO_"))
        return Segment::Nfo;
    if (upper == "CDS" || upper == "NSE_CURRENCY" || upper == "NSE_CUR" ||
        upper == "NSECD" || upper == "NSE_CD" || startsWith(upper, "CDS-") ||
        startsWith(upper, "CDS_"))
        return Segment::Cds;
    if (upper == "BSE" || upper == "BSE_EQ" || upper == "BSECM" ||
        upper == "BSE_CM" || upper == "BSE_CASH" || upper == "BSE_EQ_CASH")
        return Segment::Bse;
    if (upper == "BFO" || upper == "BSE_FNO" || upper == "BSEFO" ||
        upper == "BSE_FO" || startsWith(upper, "BFO-") ||
        startsWith(upper, "BFO_"))
        return Segment::Bfo;
    if (upper == "BCD" || upper == "BSE_CURRENCY" || upper == "BSE_CUR" ||
        upper == "BSECD" || upper == "BSE_CD" || startsWith(upper, "BCD-") ||
        startsWith(upper, "BCD_"))
        return Segment::Bcd;
    if (upper == "MCX" || upper == "MCX_COMM" || upper == "MCXFO" ||
        upper == "MCX_FO" || startsWith(upper, "MCX-") ||
        startsWith(upper, "MCX_"))
        return Segment::Mcx;
    if (upper == "MCXSX" || upper == "MCX_SX") return Segment::McxSx;
    if (upper == "NCO") return Segment::Nco;
    return std::nullopt;
}

std::string_view segmentName(Segment segment) noexcept {
    switch (segment) {
    case Segment::Indices: return "INDICES";
    case Segment::Nse: return "NSE";
    case Segment::Nfo: return "NFO";
    case Segment::Cds: return "CDS";
    case Segment::Bse: return "BSE";
    case Segment::Bfo: return "BFO";
    case Segment::Bcd: return "BCD";
    case Segment::Mcx: return "MCX";
    case Segment::McxSx: return "MCXSX";
    case Segment::Nco: return "NCO";
    }
    return "NSE";
}

Segment segmentFromToken(std::uint32_t token) noexcept {
    switch (token & 0xffu) {
    case 1: return Segment::Nse;
    case 2: return Segment::Nfo;
    case 3: return Segment::Cds;
    case 4: return Segment::Bse;
    case 5: return Segment::Bfo;
    case 6: return Segment::Bcd;
    case 7: return Segment::Mcx;
    case 8: return Segment::McxSx;
    case 9: return Segment::Indices;
    case 12: return Segment::Nco;
    default: return Segment::Nse;
    }
}

double priceDivisor(std::uint32_t token) noexcept {
    switch (token & 0xffu) {
    case 3: return 10'000'000.0; // CDS
    case 6: // BCD
    case 12: return 10'000.0;    // NCO
    default: return 100.0;
    }
}

bool isDerivativeSegment(std::string_view exchange) noexcept {
    const auto segment = parseSegment(exchange);
    if (!segment) return false;
    switch (*segment) {
    case Segment::Nfo:
    case Segment::Bfo:
    case Segment::Mcx:
    case Segment::McxSx:
    case Segment::Cds:
    case Segment::Bcd:
    case Segment::Nco:
        return true;
    default:
        return false;
    }
}

std::string canonicalExchange(std::string_view exchange) {
    const auto segment = parseSegment(exchange);
    if (segment) return std::string(segmentName(*segment));
    return upperAscii(trimField(exchange));
}

// ---------------------------------------------------------------------------
// Binary market feed
// ---------------------------------------------------------------------------

bool decodePacket(std::span<const std::byte> payload, TickPacket& out) noexcept {
    out = TickPacket{};
    if (payload.size() < 8) return false;

    const std::byte* bytes = payload.data();
    const std::size_t length = payload.size();
    out.token = readU32(bytes);
    out.segment = segmentFromToken(out.token);
    const double divisor = priceDivisor(out.token);

    const auto price = [&](std::size_t offset) {
        return finiteOrZero(static_cast<double>(readI32(bytes + offset)) / divisor);
    };
    const auto quantity = [&](std::size_t offset) {
        return finiteOrZero(static_cast<double>(readU32(bytes + offset)));
    };

    out.ltp = price(4);
    out.hasLtp = true;

    // LTP-only packet.
    if (length == 8) {
        out.mode = PacketMode::Ltp;
        return true;
    }

    // Index quote (28 bytes) and index full (32 bytes).
    if (length == 28 || length == 32) {
        out.index = true;
        out.mode = length == 28 ? PacketMode::IndexQuote : PacketMode::IndexFull;
        out.high = price(8);
        out.low = price(12);
        out.open = price(16);
        out.previousClose = price(20);
        if (length == 32) {
            const std::uint32_t seconds = readU32(bytes + 28);
            if (seconds > 0)
                out.timestampNs = static_cast<std::int64_t>(seconds) *
                                  kNanosecondsPerSecond;
        }
        return true;
    }

    // Tradable quote (44 bytes) and full (184 bytes) packets.
    if (length == 44 || length == 184) {
        out.mode = length == 44 ? PacketMode::Quote : PacketMode::Full;
        out.lastQuantity = quantity(8);
        out.averagePrice = price(12);
        out.volume = quantity(16);
        out.totalBuyQuantity = quantity(20);
        out.totalSellQuantity = quantity(24);
        out.open = price(28);
        out.high = price(32);
        out.low = price(36);
        out.previousClose = price(40);

        if (length == 184) {
            // Bytes 44-48 are the last trade timestamp; 60-64 are the exchange
            // timestamp. The exchange timestamp is the packet time.
            out.openInterest = quantity(48);
            out.oiDayHigh = quantity(52);
            out.oiDayLow = quantity(56);
            const std::uint32_t seconds = readU32(bytes + 60);
            if (seconds > 0)
                out.timestampNs = static_cast<std::int64_t>(seconds) *
                                  kNanosecondsPerSecond;

            // Ten 12-byte entries: five bids then five offers. Each entry is
            // quantity (int32), price (int32), orders (int16), two pad bytes.
            out.depthLevels = kMaxDepthLevels;
            for (std::size_t i = 0; i < kMaxDepthLevels; ++i) {
                const std::byte* bid = bytes + 64 + i * 12;
                const std::byte* ask = bytes + 64 + (5 + i) * 12;
                out.depth[i].bidSize = finiteOrZero(
                    static_cast<double>(readU32(bid)));
                out.depth[i].bidPrice = finiteOrZero(
                    static_cast<double>(readU32(bid + 4)) / divisor);
                out.depth[i].bidOrders =
                    static_cast<std::int32_t>(readU16(bid + 8));
                out.depth[i].askSize = finiteOrZero(
                    static_cast<double>(readU32(ask)));
                out.depth[i].askPrice = finiteOrZero(
                    static_cast<double>(readU32(ask + 4)) / divisor);
                out.depth[i].askOrders =
                    static_cast<std::int32_t>(readU16(ask + 8));
            }
        }
        return true;
    }

    out.mode = PacketMode::Unknown;
    return true;
}

bool decodeMessage(std::span<const std::byte> frame, PacketVisitor visitor,
                   void* context) noexcept {
    if (frame.size() < 2) return false;
    const std::uint16_t packetCount = readU16(frame.data());
    std::size_t offset = 2;
    for (std::uint16_t i = 0; i < packetCount; ++i) {
        if (offset + 2 > frame.size()) return false;
        const std::uint16_t packetLength = readU16(frame.data() + offset);
        offset += 2;
        if (packetLength == 0 || offset + packetLength > frame.size()) return false;
        TickPacket packet;
        if (!decodePacket(frame.subspan(offset, packetLength), packet)) return false;
        if (visitor && !visitor(context, packet)) return false;
        offset += packetLength;
    }
    return true;
}

void applyDepth(common::DepthBook& book, const TickPacket& packet) noexcept {
    if (packet.depthLevels == 0) return;
    const std::size_t count = std::min(packet.depthLevels, kMaxDepthLevels);

    std::array<common::DepthBook::Level, kMaxDepthLevels> bids{};
    std::array<common::DepthBook::Level, kMaxDepthLevels> asks{};
    for (std::size_t i = 0; i < count; ++i) {
        const auto& level = packet.depth[i];
        bids[i].price = level.bidPrice;
        bids[i].size = level.bidSize;
        bids[i].orders = level.bidSize > 0.0 ? level.bidOrders : -1;
        asks[i].price = level.askPrice;
        asks[i].size = level.askSize;
        asks[i].orders = level.askSize > 0.0 ? level.askOrders : -1;
    }

    book.replaceSide(common::DepthBook::Side::Bid,
                     std::span<const common::DepthBook::Level>(bids.data(), count));
    book.replaceSide(common::DepthBook::Side::Ask,
                     std::span<const common::DepthBook::Level>(asks.data(), count));
}

// ---------------------------------------------------------------------------
// Subscribe control frames
// ---------------------------------------------------------------------------

std::string subscribeMessage(std::span<const std::uint32_t> tokens, bool subscribe) {
    std::string out;
    out.reserve(32 + tokens.size() * 12);
    out += "{\"a\":\"";
    out += subscribe ? "subscribe" : "unsubscribe";
    out += "\",\"v\":[";
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        if (i != 0) out.push_back(',');
        out += std::to_string(tokens[i]);
    }
    out += "]}";
    return out;
}

std::string modeMessage(std::string_view mode,
                        std::span<const std::uint32_t> tokens) {
    std::string out;
    out.reserve(40 + tokens.size() * 12);
    out += "{\"a\":\"mode\",\"v\":[\"";
    appendJsonEscaped(out, mode);
    out += "\",[";
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        if (i != 0) out.push_back(',');
        out += std::to_string(tokens[i]);
    }
    out += "]]}";
    return out;
}

std::string urlEncode(std::string_view text) {
    constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(text.size() * 3);
    for (const unsigned char ch : text) {
        const bool unreserved = std::isalnum(ch) || ch == '-' || ch == '_' ||
                                ch == '.' || ch == '~';
        if (unreserved) {
            out.push_back(static_cast<char>(ch));
        } else {
            out.push_back('%');
            out.push_back(kHex[(ch >> 4u) & 0x0fu]);
            out.push_back(kHex[ch & 0x0fu]);
        }
    }
    return out;
}

// ---------------------------------------------------------------------------
// Dates and resolutions
// ---------------------------------------------------------------------------

std::string formatDateTimeIst(std::int64_t ns) {
    const std::int64_t seconds =
        floorDiv(ns, kNanosecondsPerSecond) + kIstOffsetSeconds;
    const std::int64_t days = floorDiv(seconds, kSecondsPerDay);
    const std::int64_t secondOfDay = seconds - days * kSecondsPerDay;
    std::int64_t year = 1970;
    unsigned month = 1;
    unsigned day = 1;
    civilFromDays(days, year, month, day);
    const int hour = static_cast<int>(secondOfDay / 3'600);
    const int minute = static_cast<int>((secondOfDay % 3'600) / 60);
    const int second = static_cast<int>(secondOfDay % 60);
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%04lld-%02u-%02u %02d:%02d:%02d",
                  static_cast<long long>(year), month, day, hour, minute, second);
    return buffer;
}

std::string formatDateUtc(std::int64_t ns) {
    return formatDateDays(dateDaysFromNs(ns, 0));
}

std::int64_t parseDateToNs(std::string_view yyyyMmDd) noexcept {
    const auto days = parseYmd(yyyyMmDd);
    if (!days) return 0;
    return *days * kSecondsPerDay * kNanosecondsPerSecond;
}

namespace {

[[nodiscard]] bool parseClockPart(std::string_view text, int& out) noexcept {
    int value = 0;
    const auto [ptr, error] =
        std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || ptr != text.data() + text.size()) return false;
    out = value;
    return true;
}

} // namespace

std::int64_t parseDateTimeIst(std::string_view text) noexcept {
    text = trimField(text);
    if (text.empty()) return 0;
    // If an explicit offset is present, let the ISO parser handle it.
    if (text.size() > 19 && (text[19] == '+' || text[19] == '-' ||
                             text[19] == 'Z')) {
        return parseIsoTimestamp(text);
    }
    if (text.size() < 19) return 0;

    int year = 0;
    int month = 0;
    int day = 0;
    int hour = 0;
    int minute = 0;
    int second = 0;
    if (text[4] != '-' || text[7] != '-' || (text[10] != ' ' && text[10] != 'T') ||
        text[13] != ':' || text[16] != ':')
        return 0;
    if (!parseClockPart(text.substr(0, 4), year) ||
        !parseClockPart(text.substr(5, 2), month) ||
        !parseClockPart(text.substr(8, 2), day) ||
        !parseClockPart(text.substr(11, 2), hour) ||
        !parseClockPart(text.substr(14, 2), minute) ||
        !parseClockPart(text.substr(17, 2), second))
        return 0;
    if (year < 1900 || year > 2200 || month < 1 || month > 12 || day < 1 ||
        day > 31 || hour < 0 || hour > 23 || minute < 0 || minute > 59 ||
        second < 0 || second > 60)
        return 0;

    const std::int64_t days =
        daysFromCivil(year, static_cast<unsigned>(month), static_cast<unsigned>(day));
    const std::int64_t seconds =
        days * kSecondsPerDay + hour * 3'600ll + minute * 60ll + second -
        kIstOffsetSeconds;
    return seconds * kNanosecondsPerSecond;
}

std::int64_t parseIsoTimestamp(std::string_view text) noexcept {
    text = trimField(text);
    if (text.size() < 19) return 0;
    if (text[4] != '-' || text[7] != '-' || (text[10] != 'T' && text[10] != ' ') ||
        text[13] != ':' || text[16] != ':')
        return 0;

    int year = 0;
    int month = 0;
    int day = 0;
    int hour = 0;
    int minute = 0;
    int second = 0;
    if (!parseClockPart(text.substr(0, 4), year) ||
        !parseClockPart(text.substr(5, 2), month) ||
        !parseClockPart(text.substr(8, 2), day) ||
        !parseClockPart(text.substr(11, 2), hour) ||
        !parseClockPart(text.substr(14, 2), minute) ||
        !parseClockPart(text.substr(17, 2), second))
        return 0;
    if (year < 1900 || year > 2200 || month < 1 || month > 12 || day < 1 ||
        day > 31 || hour < 0 || hour > 23 || minute < 0 || minute > 59 ||
        second < 0 || second > 60)
        return 0;

    // Default is IST because Kite's bare candle timestamps are IST.
    std::int64_t offsetSeconds = kIstOffsetSeconds;
    if (text.size() > 19) {
        if (text[19] == 'Z') {
            offsetSeconds = 0;
        } else if (text[19] == '+' || text[19] == '-') {
            int offsetHour = 0;
            int offsetMinute = 0;
            if (!parseClockPart(text.substr(20, 2), offsetHour)) return 0;
            std::size_t minuteIndex = 22;
            if (text.size() > 22 && text[22] == ':') minuteIndex = 23;
            if (text.size() >= minuteIndex + 2) {
                if (!parseClockPart(text.substr(minuteIndex, 2), offsetMinute))
                    return 0;
            }
            offsetSeconds = offsetHour * 3'600ll + offsetMinute * 60ll;
            if (text[19] == '-') offsetSeconds = -offsetSeconds;
        }
    }

    const std::int64_t days =
        daysFromCivil(year, static_cast<unsigned>(month), static_cast<unsigned>(day));
    const std::int64_t seconds =
        days * kSecondsPerDay + hour * 3'600ll + minute * 60ll + second -
        offsetSeconds;
    return seconds * kNanosecondsPerSecond;
}

std::optional<Resolution> chooseResolution(std::int64_t requestedSeconds) noexcept {
    if (requestedSeconds < 60) return std::nullopt;

    if (requestedSeconds >= kSecondsPerDay) {
        Resolution resolution;
        resolution.intraday = false;
        resolution.intervalName = "day";
        resolution.sourceSeconds = kSecondsPerDay;
        resolution.requestedSeconds = requestedSeconds;
        resolution.native = requestedSeconds == kSecondsPerDay;
        // Kite documents 2000 days per daily request; keep a one-day margin.
        resolution.maxDaysPerRequest = 1'999;
        return resolution;
    }

    struct Candidate {
        std::int64_t seconds;
        const char* name;
        int maxDays;
    };
    static constexpr Candidate kCandidates[] = {
        {60, "minute", 59},
        {180, "3minute", 99},
        {300, "5minute", 99},
        {600, "10minute", 99},
        {900, "15minute", 199},
        {1'800, "30minute", 199},
        {3'600, "60minute", 399},
    };

    const Candidate* best = &kCandidates[0];
    for (const auto& candidate : kCandidates) {
        if (candidate.seconds <= requestedSeconds) best = &candidate;
    }

    Resolution resolution;
    resolution.intraday = true;
    resolution.intervalName = best->name;
    resolution.sourceSeconds = best->seconds;
    resolution.requestedSeconds = requestedSeconds;
    resolution.native = best->seconds == requestedSeconds;
    resolution.maxDaysPerRequest = best->maxDays;
    return resolution;
}

// ---------------------------------------------------------------------------
// Instrument master
// ---------------------------------------------------------------------------

bool parseInstrumentCsv(std::string_view csv, std::vector<InstrumentRecord>& out) {
    // Kite's dump may begin with a UTF-8 BOM.
    if (csv.size() >= 3 && static_cast<unsigned char>(csv[0]) == 0xEF &&
        static_cast<unsigned char>(csv[1]) == 0xBB &&
        static_cast<unsigned char>(csv[2]) == 0xBF)
        csv.remove_prefix(3);

    std::vector<std::string_view> fields;
    fields.reserve(16);

    int tokenIndex = -1;
    int symbolIndex = -1;
    int nameIndex = -1;
    int expiryIndex = -1;
    int strikeIndex = -1;
    int lotSizeIndex = -1;
    int instrumentTypeIndex = -1;
    int segmentIndex = -1;
    int exchangeIndex = -1;
    bool headerSeen = false;

    bool parsedAny = false;
    std::size_t begin = 0;
    while (begin <= csv.size()) {
        const std::size_t end = csv.find('\n', begin);
        std::string_view line = end == std::string_view::npos
            ? csv.substr(begin) : csv.substr(begin, end - begin);
        begin = end == std::string_view::npos ? csv.size() + 1 : end + 1;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (trimField(line).empty()) continue;
        splitCsvLine(line, fields);
        if (fields.empty()) continue;

        if (!headerSeen) {
            headerSeen = true;
            const auto find = [&](std::string_view name) -> int {
                for (std::size_t i = 0; i < fields.size(); ++i) {
                    if (upperAscii(trimField(fields[i])) == name)
                        return static_cast<int>(i);
                }
                return -1;
            };
            tokenIndex = find("INSTRUMENT_TOKEN");
            symbolIndex = find("TRADINGSYMBOL");
            nameIndex = find("NAME");
            expiryIndex = find("EXPIRY");
            strikeIndex = find("STRIKE");
            lotSizeIndex = find("LOT_SIZE");
            instrumentTypeIndex = find("INSTRUMENT_TYPE");
            segmentIndex = find("SEGMENT");
            exchangeIndex = find("EXCHANGE");
            if (tokenIndex < 0 || symbolIndex < 0 || exchangeIndex < 0) return false;
            continue;
        }

        const auto field = [&](int index) -> std::string_view {
            if (index < 0 || static_cast<std::size_t>(index) >= fields.size())
                return {};
            return fields[static_cast<std::size_t>(index)];
        };

        const std::string token = upperAscii(trimField(field(tokenIndex)));
        const std::string symbol = upperAscii(trimField(field(symbolIndex)));
        if (!allDigits(token) || symbol.empty()) continue;

        const std::string exchange =
            canonicalExchange(field(exchangeIndex));
        if (exchange.empty()) continue;
        const std::string segment = upperAscii(trimField(field(segmentIndex)));
        std::string instrumentType =
            upperAscii(trimField(field(instrumentTypeIndex)));

        const bool isIndex = contains(segment, "INDICES") ||
                             instrumentType == "INDEX";
        // Kite leaves instrument_type blank for index rows; describe them
        // explicitly so the catalog keeps every index the chart can search.
        if (instrumentType.empty() && isIndex) instrumentType = "INDEX";
        if (instrumentType.empty()) continue;

        const bool isOption = instrumentType == "CE" || instrumentType == "PE";
        const bool isFuture = instrumentType == "FUT";

        InstrumentRecord record;
        record.exchange = exchange;
        record.segment = segment;
        record.instrumentType = instrumentType;
        record.isOption = isOption;
        record.isFuture = isFuture;
        record.isIndex = isIndex;
        record.expiryNs = parseDateToNs(field(expiryIndex));
        record.strike = parseNumber(field(strikeIndex), 0.0);
        const std::string right = instrumentType;
        record.right = right == "PE" ? vc::OptionRight::Put : vc::OptionRight::Call;
        if (isOption && (record.strike <= 0.0 || record.expiryNs <= 0)) continue;

        const std::string displayName = trimField(field(nameIndex)).empty()
            ? symbol
            : std::string(trimField(field(nameIndex)));
        if (isOption || isFuture)
            record.underlyingCode = inferUnderlying(symbol, field(nameIndex));
        else if (isIndex)
            record.underlyingCode = underlyingCode(displayName);
        else
            record.underlyingCode = underlyingCode(symbol);

        const double lotSize = parseNumber(field(lotSizeIndex), 1.0);

        record.instrument.id = token;
        record.instrument.name = displayName;
        record.instrument.symbol = symbol;
        record.instrument.exchange = exchange;
        record.instrument.supportsOptions = isOption || isIndex;
        record.instrument.isIndex = isIndex;
        record.instrument.contractMultiplier = lotSize > 0.0 ? lotSize : 1.0;

        out.push_back(std::move(record));
        parsedAny = true;
    }
    return parsedAny;
}

std::string underlyingCode(std::string_view symbol) noexcept {
    std::string_view text = trimField(symbol);
    if (const auto colon = text.find(':'); colon != std::string_view::npos)
        text.remove_prefix(colon + 1);

    std::string code;
    code.reserve(text.size());
    for (const unsigned char ch : text) {
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == '-')
            continue;
        code.push_back(static_cast<char>(std::toupper(ch)));
    }

    constexpr std::string_view suffixes[] = {"EQ", "BE", "BZ", "SM", "ST",
                                             "INDEX", "FUT"};
    for (const std::string_view suffix : suffixes) {
        if (code.size() > suffix.size() &&
            code.compare(code.size() - suffix.size(), suffix.size(), suffix) == 0) {
            code.resize(code.size() - suffix.size());
            break;
        }
    }

    if (code == "NIFTY50" || code == "NIFTY50INDEX" ||
        code == "NIFTYFIFTY" || code == "NIFTY")
        return "NIFTY";
    if (code == "NIFTYBANK" || code == "BANKNIFTYINDEX" ||
        code == "BANKNIFTY50" || code == "BANKNIFTY")
        return "BANKNIFTY";
    if (code == "NIFTYNXT50" || code == "NIFTYNEXT50" ||
        code == "NIFTYNXT50INDEX")
        return "NIFTYNXT50";
    if (code == "NIFTYFINSERVICE" || code == "NIFTYFINANCIALSERVICE" ||
        code == "FINNIFTYINDEX" || code == "FINNIFTY")
        return "FINNIFTY";
    if (code == "NIFTYMIDSELECT" || code == "NIFTYMIDCAPSELECT" ||
        code == "MIDCPNIFTYINDEX" || code == "MIDCPNIFTY")
        return "MIDCPNIFTY";
    if (code == "SENSEX50") return "SENSEX";
    return code;
}

std::string formatStrikeCompact(double strike) {
    if (!std::isfinite(strike) || strike <= 0.0) return "0";
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%.4f", strike);
    std::string text(buffer);
    while (!text.empty() && text.back() == '0') text.pop_back();
    if (!text.empty() && text.back() == '.') text.pop_back();
    return text.empty() ? "0" : text;
}

std::string sha256Hex(std::string_view text) {
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int digestLength = 0;
    EVP_MD_CTX* context = EVP_MD_CTX_new();
    if (!context) return {};
    const bool ok =
        EVP_DigestInit_ex(context, EVP_sha256(), nullptr) == 1 &&
        EVP_DigestUpdate(context, text.data(), text.size()) == 1 &&
        EVP_DigestFinal_ex(context, digest, &digestLength) == 1;
    EVP_MD_CTX_free(context);
    if (!ok) return {};

    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(digestLength * 2);
    for (unsigned int i = 0; i < digestLength; ++i) {
        out.push_back(kHex[(digest[i] >> 4u) & 0x0fu]);
        out.push_back(kHex[digest[i] & 0x0fu]);
    }
    return out;
}

} // namespace vc::brokers::zerodha
