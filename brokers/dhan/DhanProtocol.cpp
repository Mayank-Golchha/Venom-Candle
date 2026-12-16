#include "DhanProtocol.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <limits>
#include <system_error>

namespace vc::brokers::dhan {

namespace {

constexpr std::int64_t kSecondsPerDay = 86'400ll;
constexpr std::int64_t kNanosecondsPerSecond = 1'000'000'000ll;
constexpr std::int64_t kIstOffsetSeconds = 19'800ll; // UTC+05:30

[[nodiscard]] std::uint16_t readU16(const std::byte* p) noexcept {
    return static_cast<std::uint16_t>(static_cast<std::uint8_t>(p[0])) |
           static_cast<std::uint16_t>(static_cast<std::uint8_t>(p[1]) << 8u);
}

[[nodiscard]] std::uint32_t readU32(const std::byte* p) noexcept {
    return static_cast<std::uint32_t>(static_cast<std::uint8_t>(p[0])) |
           (static_cast<std::uint32_t>(static_cast<std::uint8_t>(p[1])) << 8u) |
           (static_cast<std::uint32_t>(static_cast<std::uint8_t>(p[2])) << 16u) |
           (static_cast<std::uint32_t>(static_cast<std::uint8_t>(p[3])) << 24u);
}

[[nodiscard]] std::int32_t readI32(const std::byte* p) noexcept {
    return static_cast<std::int32_t>(readU32(p));
}

[[nodiscard]] float readF32(const std::byte* p) noexcept {
    const std::uint32_t bits = readU32(p);
    float value = 0.0f;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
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

[[nodiscard]] bool endsWith(std::string_view text, std::string_view suffix) noexcept {
    return text.size() >= suffix.size() &&
           text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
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
    const unsigned doy =
        doe - (365u * yoe + yoe / 4u - yoe / 100u);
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
    return daysFromCivil(year, static_cast<unsigned>(month), static_cast<unsigned>(day));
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

} // namespace

// ---------------------------------------------------------------------------
// Exchange segments
// ---------------------------------------------------------------------------

std::optional<Segment> parseSegment(std::string_view name) noexcept {
    const std::string upper = upperAscii(trimField(name));
    if (upper == "IDX_I" || upper == "IDXI" || upper == "INDEX" || upper == "IDX")
        return Segment::IdxI;
    if (upper == "NSE_EQ" || upper == "NSE" || upper == "NSE_CM" || upper == "NSE_CASH" ||
        upper == "NSECM")
        return Segment::NseEq;
    if (upper == "NSE_FNO" || upper == "NFO" || upper == "NSE_FO" || upper == "NSEFO" ||
        upper == "NSE_FNO_FUT")
        return Segment::NseFno;
    if (upper == "NSE_CURRENCY" || upper == "NSE_CUR" || upper == "NSECD" ||
        upper == "NSE_CD")
        return Segment::NseCurrency;
    if (upper == "BSE_EQ" || upper == "BSE" || upper == "BSE_CM" || upper == "BSE_CASH" ||
        upper == "BSECM")
        return Segment::BseEq;
    if (upper == "MCX_COMM" || upper == "MCX" || upper == "MCX_FO" || upper == "MCXFO" ||
        upper == "MCX_COMMODITY")
        return Segment::McxComm;
    if (upper == "BSE_CURRENCY" || upper == "BSE_CUR" || upper == "BSECD")
        return Segment::BseCurrency;
    if (upper == "BSE_FNO" || upper == "BFO" || upper == "BSE_FO" || upper == "BSEFO")
        return Segment::BseFno;
    return std::nullopt;
}

std::string_view segmentName(Segment segment) noexcept {
    switch (segment) {
    case Segment::IdxI: return "IDX_I";
    case Segment::NseEq: return "NSE_EQ";
    case Segment::NseFno: return "NSE_FNO";
    case Segment::NseCurrency: return "NSE_CURRENCY";
    case Segment::BseEq: return "BSE_EQ";
    case Segment::McxComm: return "MCX_COMM";
    case Segment::BseCurrency: return "BSE_CURRENCY";
    case Segment::BseFno: return "BSE_FNO";
    }
    return "NSE_EQ";
}

std::optional<Segment> segmentFromCode(std::uint8_t code) noexcept {
    switch (code) {
    case 0: return Segment::IdxI;
    case 1: return Segment::NseEq;
    case 2: return Segment::NseFno;
    case 3: return Segment::NseCurrency;
    case 4: return Segment::BseEq;
    case 5: return Segment::McxComm;
    case 7: return Segment::BseCurrency;
    case 8: return Segment::BseFno;
    default: return std::nullopt;
    }
}

// ---------------------------------------------------------------------------
// Binary market feed
// ---------------------------------------------------------------------------

bool decodePacket(std::span<const std::byte> data, FeedPacket& out) noexcept {
    out = FeedPacket{};
    if (data.size() < 8) return false;

    const std::byte* bytes = data.data();
    out.code = static_cast<std::uint8_t>(bytes[0]);
    out.length = readU16(bytes + 1);
    out.segmentCode = static_cast<std::uint8_t>(bytes[3]);
    out.securityId = readI32(bytes + 4);

    if (out.length < 8 || data.size() < out.length) return false;

    const auto payload = [&](std::size_t offset) { return bytes + offset; };
    switch (out.code) {
    case 1: // Index packet (same layout as ticker)
    case 2: // Ticker
        if (out.length < 16) return false;
        out.ltp = finiteOrZero(readF32(payload(8)));
        out.lastTradeTime = readU32(payload(12));
        break;
    case 4: // Quote
        if (out.length < 50) return false;
        out.ltp = finiteOrZero(readF32(payload(8)));
        out.lastTradeQuantity = readU16(payload(12));
        out.lastTradeTime = readU32(payload(14));
        out.averagePrice = finiteOrZero(readF32(payload(18)));
        out.volume = readI32(payload(22));
        out.totalSellQuantity = readI32(payload(26));
        out.totalBuyQuantity = readI32(payload(30));
        out.open = finiteOrZero(readF32(payload(34)));
        out.close = finiteOrZero(readF32(payload(38)));
        out.high = finiteOrZero(readF32(payload(42)));
        out.low = finiteOrZero(readF32(payload(46)));
        break;
    case 5: // Open interest
        if (out.length < 12) return false;
        out.openInterest = readI32(payload(8));
        break;
    case 6: // Previous close
        if (out.length < 16) return false;
        out.previousClose = finiteOrZero(readF32(payload(8)));
        out.previousOpenInterest = readI32(payload(12));
        break;
    case 7: // Market status (header only)
        out.marketStatus = 0;
        break;
    case 8: { // Full packet with five-level depth
        if (out.length < 162) return false;
        out.ltp = finiteOrZero(readF32(payload(8)));
        out.lastTradeQuantity = readU16(payload(12));
        out.lastTradeTime = readU32(payload(14));
        out.averagePrice = finiteOrZero(readF32(payload(18)));
        out.volume = readI32(payload(22));
        out.totalSellQuantity = readI32(payload(26));
        out.totalBuyQuantity = readI32(payload(30));
        out.openInterest = readI32(payload(34));
        out.oiDayHigh = readI32(payload(38));
        out.oiDayLow = readI32(payload(42));
        out.open = finiteOrZero(readF32(payload(46)));
        out.close = finiteOrZero(readF32(payload(50)));
        out.high = finiteOrZero(readF32(payload(54)));
        out.low = finiteOrZero(readF32(payload(58)));
        const std::byte* depth = payload(62);
        out.depthLevels = kMaxDepthLevels;
        for (std::size_t i = 0; i < kMaxDepthLevels; ++i) {
            const std::byte* level = depth + i * 20;
            out.depth[i].bidSize = static_cast<double>(readU32(level));
            out.depth[i].askSize = static_cast<double>(readU32(level + 4));
            out.depth[i].bidOrders = static_cast<std::int32_t>(readU16(level + 8));
            out.depth[i].askOrders = static_cast<std::int32_t>(readU16(level + 10));
            out.depth[i].bidPrice = finiteOrZero(readF32(level + 12));
            out.depth[i].askPrice = finiteOrZero(readF32(level + 16));
        }
        break;
    }
    case 3: { // Legacy market-depth packet: LTP + 100-byte depth
        if (out.length < 112) return false;
        out.ltp = finiteOrZero(readF32(payload(8)));
        const std::byte* depth = payload(12);
        out.depthLevels = kMaxDepthLevels;
        for (std::size_t i = 0; i < kMaxDepthLevels; ++i) {
            const std::byte* level = depth + i * 20;
            out.depth[i].bidSize = static_cast<double>(readU32(level));
            out.depth[i].askSize = static_cast<double>(readU32(level + 4));
            out.depth[i].bidOrders = static_cast<std::int32_t>(readU16(level + 8));
            out.depth[i].askOrders = static_cast<std::int32_t>(readU16(level + 10));
            out.depth[i].bidPrice = finiteOrZero(readF32(level + 12));
            out.depth[i].askPrice = finiteOrZero(readF32(level + 16));
        }
        break;
    }
    case 50: // Feed disconnect
        if (out.length < 10) return false;
        out.disconnectCode = readU16(payload(8));
        break;
    default:
        break;
    }
    return true;
}

bool decodePackets(std::span<const std::byte> data, PacketVisitor visitor,
                   void* context) noexcept {
    std::size_t offset = 0;
    while (offset < data.size()) {
        FeedPacket packet;
        const auto remaining = data.subspan(offset);
        if (!decodePacket(remaining, packet)) return false;
        if (packet.length == 0) return false;
        if (visitor && !visitor(context, packet)) return false;
        offset += packet.length;
    }
    return true;
}

void applyDepth(common::DepthBook& book, const FeedPacket& packet) noexcept {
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

std::string subscribeMessage(
    std::span<const std::pair<Segment, std::string>> instruments,
    bool subscribe, bool full) {
    int requestCode = 0;
    if (full) requestCode = subscribe ? 21 : 22;
    else requestCode = subscribe ? 15 : 16;

    std::string out;
    out.reserve(64 + instruments.size() * 64);
    out += "{\"RequestCode\":";
    out += std::to_string(requestCode);
    out += ",\"InstrumentCount\":";
    out += std::to_string(instruments.size());
    out += ",\"InstrumentList\":[";
    for (std::size_t i = 0; i < instruments.size(); ++i) {
        if (i != 0) out.push_back(',');
        out += "{\"ExchangeSegment\":\"";
        const std::string_view name = segmentName(instruments[i].first);
        out.append(name.data(), name.size());
        out += "\",\"SecurityId\":\"";
        appendJsonEscaped(out, instruments[i].second);
        out += "\"}";
    }
    out += "]}";
    return out;
}

bool decodeFullDepthFrame(std::span<const std::byte> data,
                          std::size_t maxLevels,
                          std::vector<FullDepthUpdate>& out) {
    out.clear();
    if (maxLevels != 20 && maxLevels != 200) return false;
    std::size_t offset = 0;
    while (offset < data.size()) {
        if (data.size() - offset < 12) return false;
        const auto* p = data.data() + offset;
        const std::size_t length = static_cast<std::uint16_t>(
            static_cast<std::uint8_t>(p[0]) |
            (static_cast<std::uint16_t>(static_cast<std::uint8_t>(p[1])) << 8u));
        const std::uint8_t code = static_cast<std::uint8_t>(p[2]);
        const std::uint8_t segment = static_cast<std::uint8_t>(p[3]);
        const std::int32_t securityId = readI32(p + 4);
        const std::uint32_t rows = readU32(p + 8);
        if (length < 12 || length > data.size() - offset) return false;

        FullDepthUpdate update;
        update.code = code;
        update.segmentCode = segment;
        update.securityId = securityId;
        update.errorCode = rows;
        if (code == 41 || code == 51) {
            constexpr std::size_t kRowBytes = 16; // float64 price, uint32 qty, uint32 orders
            const std::size_t available = (length - 12) / kRowBytes;
            const std::size_t count = std::min({maxLevels,
                static_cast<std::size_t>(rows == 0 ? maxLevels : rows), available});
            update.levels.reserve(count);
            for (std::size_t i = 0; i < count; ++i) {
                const auto* row = p + 12 + i * kRowBytes;
                std::uint64_t bits = 0;
                for (unsigned b = 0; b < 8; ++b)
                    bits |= static_cast<std::uint64_t>(static_cast<std::uint8_t>(row[b])) << (8u * b);
                double price = 0.0;
                std::memcpy(&price, &bits, sizeof(price));
                const double quantity = static_cast<double>(readU32(row + 8));
                const auto orders = static_cast<std::int32_t>(readU32(row + 12));
                if (std::isfinite(price) && price > 0.0 && quantity > 0.0)
                    update.levels.push_back({price, quantity, orders});
            }
        }
        out.push_back(std::move(update));
        offset += length;
    }
    return true;
}

std::string fullDepthSubscribeMessage(
    std::span<const std::pair<Segment, std::string>> instruments,
    std::size_t depthLevels) {
    if (depthLevels != 20 && depthLevels != 200) return {};
    std::string out;
    if (depthLevels == 200) {
        if (instruments.empty()) return {};
        out = "{\"RequestCode\":23,\"ExchangeSegment\":\"";
        const std::string_view segment = segmentName(instruments.front().first);
        out.append(segment.data(), segment.size());
        out += "\",\"SecurityId\":\"";
        appendJsonEscaped(out, instruments.front().second);
        out += "\"}";
        return out;
    }
    if (instruments.empty() || instruments.size() > 50) return {};
    out = "{\"RequestCode\":23,\"InstrumentCount\":";
    out += std::to_string(instruments.size());
    out += ",\"InstrumentList\":[";
    for (std::size_t i = 0; i < instruments.size(); ++i) {
        if (i) out.push_back(',');
        out += "{\"ExchangeSegment\":\"";
        const std::string_view segment = segmentName(instruments[i].first);
        out.append(segment.data(), segment.size());
        out += "\",\"SecurityId\":\"";
        appendJsonEscaped(out, instruments[i].second);
        out += "\"}";
    }
    out += "]}";
    return out;
}

std::string disconnectMessage() {
    return "{\"RequestCode\":12}";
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

std::string formatDateIst(std::int64_t ns) {
    return formatDateDays(dateDaysFromNs(ns, kIstOffsetSeconds));
}

std::string formatDateUtc(std::int64_t ns) {
    return formatDateDays(dateDaysFromNs(ns, 0));
}

std::int64_t parseDateToNs(std::string_view yyyyMmDd) noexcept {
    const auto days = parseYmd(yyyyMmDd);
    if (!days) return 0;
    return *days * kSecondsPerDay * kNanosecondsPerSecond;
}

std::int64_t parseDateTimeIst(std::string_view text) noexcept {
    text = trimField(text);
    if (text.empty()) return 0;

    int year = 0;
    int month = 0;
    int day = 0;
    int hour = 0;
    int minute = 0;
    int second = 0;

    // "DD/MM/YYYY HH:MM:SS" (Dhan REST quote timestamps).
    if (text.size() >= 19 && text[2] == '/' && text[5] == '/') {
        const auto parse = [](std::string_view part, int& out) noexcept {
            int value = 0;
            const auto [ptr, error] =
                std::from_chars(part.data(), part.data() + part.size(), value);
            if (error != std::errc{} || ptr != part.data() + part.size()) return false;
            out = value;
            return true;
        };
        if (!parse(text.substr(0, 2), day) || !parse(text.substr(3, 2), month) ||
            !parse(text.substr(6, 4), year) || !parse(text.substr(11, 2), hour) ||
            !parse(text.substr(14, 2), minute) || !parse(text.substr(17, 2), second))
            return 0;
    } else if (text.size() >= 19 && text[4] == '-' && text[7] == '-') {
        // ISO-like "YYYY-MM-DD HH:MM:SS" or "YYYY-MM-DDTHH:MM:SS".
        const auto parse = [](std::string_view part, int& out) noexcept {
            int value = 0;
            const auto [ptr, error] =
                std::from_chars(part.data(), part.data() + part.size(), value);
            if (error != std::errc{} || ptr != part.data() + part.size()) return false;
            out = value;
            return true;
        };
        if (!parse(text.substr(0, 4), year) || !parse(text.substr(5, 2), month) ||
            !parse(text.substr(8, 2), day) || !parse(text.substr(11, 2), hour) ||
            !parse(text.substr(14, 2), minute) || !parse(text.substr(17, 2), second))
            return 0;
    } else {
        return 0;
    }

    if (year < 1900 || year > 2200 || month < 1 || month > 12 || day < 1 || day > 31 ||
        hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 60)
        return 0;

    const std::int64_t days =
        daysFromCivil(year, static_cast<unsigned>(month), static_cast<unsigned>(day));
    const std::int64_t seconds =
        days * kSecondsPerDay + hour * 3'600ll + minute * 60ll + second - kIstOffsetSeconds;
    return seconds * kNanosecondsPerSecond;
}

std::optional<Resolution> chooseResolution(std::int64_t requestedSeconds) noexcept {
    if (requestedSeconds < 60) return std::nullopt;

    if (requestedSeconds >= kSecondsPerDay) {
        Resolution resolution;
        resolution.intraday = false;
        resolution.intervalMinutes = 0;
        resolution.sourceSeconds = kSecondsPerDay;
        resolution.requestedSeconds = requestedSeconds;
        resolution.native = requestedSeconds == kSecondsPerDay;
        // Daily history is available back to inception; a decade per request
        // keeps the number of round-trips small while staying well within the
        // endpoint's published range.
        resolution.maxDaysPerRequest = 3'650;
        return resolution;
    }

    static constexpr std::int64_t kIntervals[] = {60, 300, 900, 1'500, 3'600};
    std::int64_t best = kIntervals[0];
    for (const std::int64_t interval : kIntervals) {
        if (interval <= requestedSeconds) best = interval;
    }

    Resolution resolution;
    resolution.intraday = true;
    resolution.intervalMinutes = static_cast<int>(best / 60);
    resolution.sourceSeconds = best;
    resolution.requestedSeconds = requestedSeconds;
    resolution.native = best == requestedSeconds;
    // Dhan publishes 90 days per intraday request; 89 leaves a safety margin.
    resolution.maxDaysPerRequest = 89;
    return resolution;
}

// ---------------------------------------------------------------------------
// Instrument master
// ---------------------------------------------------------------------------

bool parseInstrumentCsv(std::string_view csv, std::vector<InstrumentRecord>& out) {
    std::vector<std::string_view> fields;
    fields.reserve(32);

    int exchangeIndex = -1;
    int segmentIndex = -1;
    int securityIdIndex = -1;
    int instrumentIndex = -1;
    int underlyingSecurityIdIndex = -1;
    int underlyingSymbolIndex = -1;
    int symbolNameIndex = -1;
    int displayNameIndex = -1;
    int seriesIndex = -1;
    int lotSizeIndex = -1;
    int expiryIndex = -1;
    int strikeIndex = -1;
    int optionTypeIndex = -1;
    int tickSizeIndex = -1;
    bool headerSeen = false;

    bool parsedAny = false;
    std::size_t begin = 0;
    while (begin <= csv.size()) {
        const std::size_t end = csv.find('\n', begin);
        const std::string_view line = end == std::string_view::npos
            ? csv.substr(begin) : csv.substr(begin, end - begin);
        begin = end == std::string_view::npos ? csv.size() + 1 : end + 1;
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
            exchangeIndex = find("EXCH_ID");
            segmentIndex = find("SEGMENT");
            securityIdIndex = find("SECURITY_ID");
            instrumentIndex = find("INSTRUMENT");
            underlyingSecurityIdIndex = find("UNDERLYING_SECURITY_ID");
            underlyingSymbolIndex = find("UNDERLYING_SYMBOL");
            symbolNameIndex = find("SYMBOL_NAME");
            displayNameIndex = find("DISPLAY_NAME");
            seriesIndex = find("SERIES");
            lotSizeIndex = find("LOT_SIZE");
            expiryIndex = find("SM_EXPIRY_DATE");
            strikeIndex = find("STRIKE_PRICE");
            optionTypeIndex = find("OPTION_TYPE");
            tickSizeIndex = find("TICK_SIZE");
            if (securityIdIndex < 0 || symbolNameIndex < 0) return false;
            continue;
        }

        const auto field = [&](int index) -> std::string_view {
            if (index < 0 || static_cast<std::size_t>(index) >= fields.size())
                return {};
            return fields[static_cast<std::size_t>(index)];
        };

        const std::string exchange = upperAscii(trimField(field(exchangeIndex)));
        const std::string segmentText = upperAscii(trimField(field(segmentIndex)));
        std::optional<Segment> segment;
        if (segmentText == "I") {
            segment = Segment::IdxI;
        } else if (exchange == "NSE" && segmentText == "E") {
            segment = Segment::NseEq;
        } else if (exchange == "NSE" && segmentText == "D") {
            segment = Segment::NseFno;
        } else if (exchange == "NSE" && segmentText == "C") {
            segment = Segment::NseCurrency;
        } else if (exchange == "BSE" && segmentText == "E") {
            segment = Segment::BseEq;
        } else if (exchange == "BSE" && segmentText == "D") {
            segment = Segment::BseFno;
        } else if (exchange == "BSE" && segmentText == "C") {
            segment = Segment::BseCurrency;
        } else if (exchange == "MCX" && segmentText == "M") {
            segment = Segment::McxComm;
        }
        if (!segment) continue;

        const std::string securityId = upperAscii(trimField(field(securityIdIndex)));
        if (securityId.empty()) continue;

        const std::string instrumentType =
            upperAscii(trimField(field(instrumentIndex)));
        const std::string series = upperAscii(trimField(field(seriesIndex)));
        const std::string symbol = trimField(field(symbolNameIndex)).empty()
            ? std::string(trimField(field(displayNameIndex)))
            : std::string(trimField(field(symbolNameIndex)));
        if (symbol.empty()) continue;

        InstrumentRecord record;
        record.segment = *segment;
        record.instrumentType = instrumentType.empty() ? series : instrumentType;
        record.isIndex = record.instrumentType == "INDEX";
        record.isOption = record.instrumentType.rfind("OPT", 0) == 0;
        record.isFuture = record.instrumentType.rfind("FUT", 0) == 0;

        const std::string underlyingText =
            trimField(field(underlyingSymbolIndex)).empty()
                ? symbol
                : std::string(trimField(field(underlyingSymbolIndex)));
        record.underlyingCode = underlyingCode(underlyingText);

        record.expiryNs = parseDateToNs(field(expiryIndex));
        record.strike = parseNumber(field(strikeIndex), 0.0);
        const std::string right = upperAscii(trimField(field(optionTypeIndex)));
        record.right = right == "PE" ? vc::OptionRight::Put : vc::OptionRight::Call;
        if (record.isOption && right != "CE" && right != "PE") continue;
        if (record.isOption && (record.strike <= 0.0 || record.expiryNs <= 0)) continue;

        const double lotSize = parseNumber(field(lotSizeIndex), 1.0);
        const double tickSize = parseNumber(field(tickSizeIndex), 0.0);

        record.instrument.id = securityId;
        record.instrument.name = trimField(field(displayNameIndex)).empty()
            ? symbol
            : std::string(trimField(field(displayNameIndex)));
        record.instrument.symbol = symbol;
        record.instrument.exchange = std::string(segmentName(*segment));
        record.instrument.supportsOptions = record.isOption || record.isIndex;
        record.instrument.isIndex = record.isIndex;
        record.instrument.contractMultiplier = lotSize > 0.0 ? lotSize : 1.0;
        (void)underlyingSecurityIdIndex;
        (void)tickSize;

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
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') continue;
        code.push_back(static_cast<char>(std::toupper(ch)));
    }

    constexpr std::string_view suffixes[] = {"-EQ", "-BE", "-BZ", "-SM", "-ST",
                                             "-INDEX", "-FUT"};
    for (const std::string_view suffix : suffixes) {
        if (code.size() > suffix.size() && endsWith(code, suffix)) {
            code.resize(code.size() - suffix.size());
            break;
        }
    }

    if (code == "NIFTY50" || code == "NIFTY50INDEX") return "NIFTY";
    if (code == "NIFTYBANK" || code == "BANKNIFTYINDEX" || code == "BANKNIFTY50")
        return "BANKNIFTY";
    if (code == "NIFTYNXT50INDEX") return "NIFTYNXT50";
    return code;
}

std::string wireKey(Segment segment, std::string_view securityId) {
    std::string out;
    out.reserve(securityId.size() + 4);
    out += std::to_string(static_cast<int>(segment));
    out.push_back(':');
    out.append(securityId.data(), securityId.size());
    return out;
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

} // namespace vc::brokers::dhan
