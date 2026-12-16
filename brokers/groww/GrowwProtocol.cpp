#include "GrowwProtocol.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <system_error>

#include <openssl/evp.h>

namespace vc::brokers::groww {

namespace {

constexpr std::int64_t kSecondsPerDay = 86'400ll;
constexpr std::int64_t kNanosecondsPerSecond = 1'000'000'000ll;
constexpr std::int64_t kIstOffsetSeconds = 19'800ll; // UTC+05:30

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

[[nodiscard]] bool parseClockPart(std::string_view text, int& out) noexcept {
    int value = 0;
    const auto [ptr, error] =
        std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || ptr != text.data() + text.size()) return false;
    out = value;
    return true;
}

[[nodiscard]] std::string inferUnderlying(std::string_view growwSymbol,
                                          std::string_view underline) {
    if (!trimField(underline).empty()) return underlyingCode(underline);
    // NSE-NIFTY-30Sep25-24650-CE -> NIFTY
    std::string_view text = trimField(growwSymbol);
    if (const auto dash = text.find('-'); dash != std::string_view::npos) {
        text.remove_prefix(dash + 1);
        if (const auto next = text.find('-'); next != std::string_view::npos)
            text = text.substr(0, next);
    }
    return underlyingCode(text);
}

} // namespace

// ---------------------------------------------------------------------------
// Exchanges and segments
// ---------------------------------------------------------------------------

std::optional<Segment> parseSegment(std::string_view name) noexcept {
    std::string upper = upperAscii(trimField(name));
    upper.erase(std::remove(upper.begin(), upper.end(), ' '), upper.end());

    if (upper == "CASH" || upper == "EQ" || upper == "EQUITY" ||
        upper == "NSE" || upper == "NSE_EQ" || upper == "NSE_CASH" ||
        upper == "BSE" || upper == "BSE_EQ" || upper == "BSE_CASH" ||
        upper == "NSE_CM" || upper == "BSE_CM")
        return Segment::Cash;
    if (upper == "FNO" || upper == "FNO_FUT" || upper == "FNO_OPT" ||
        upper == "NFO" || upper == "NSE_FNO" || upper == "NSE_FO" ||
        upper == "BFO" || upper == "BSE_FNO" || upper == "BSE_FO" ||
        upper == "DERIVATIVE" || upper == "DERIVATIVES")
        return Segment::Fno;
    return std::nullopt;
}

std::string_view segmentName(Segment segment) noexcept {
    return segment == Segment::Fno ? "FNO" : "CASH";
}

std::string canonicalExchange(std::string_view exchange) {
    std::string upper = upperAscii(trimField(exchange));
    upper.erase(std::remove(upper.begin(), upper.end(), ' '), upper.end());
    if (upper.empty()) return {};
    if (upper == "NSE" || upper == "NSE_EQ" || upper == "NSE_FNO" ||
        upper == "NSE_FO" || upper == "NFO" || upper == "NSECM" ||
        upper == "NSE_CM" || upper == "NSE_CASH" || upper == "NSEFO" ||
        upper == "NSE_CURRENCY")
        return "NSE";
    if (upper == "BSE" || upper == "BSE_EQ" || upper == "BSE_FNO" ||
        upper == "BSE_FO" || upper == "BFO" || upper == "BSECM" ||
        upper == "BSE_CM" || upper == "BSE_CASH" || upper == "BSEFO")
        return "BSE";
    return upper;
}

bool isDerivativeType(std::string_view instrumentType) noexcept {
    const std::string type = upperAscii(trimField(instrumentType));
    return type == "CE" || type == "PE" || type == "FUT" || type == "FUTURE" ||
           type == "OPTION" || type == "OPT" || type == "FNO";
}

// ---------------------------------------------------------------------------
// Small string helpers
// ---------------------------------------------------------------------------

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

std::string ltpKey(std::string_view exchange, std::string_view tradingSymbol) {
    std::string key;
    key.reserve(exchange.size() + tradingSymbol.size() + 1);
    const std::string canonical = canonicalExchange(exchange);
    key.append(canonical.empty() ? exchange.data() : canonical.data(),
               canonical.empty() ? exchange.size() : canonical.size());
    key.push_back('_');
    key.append(tradingSymbol.data(), tradingSymbol.size());
    return key;
}

std::string quoteKey(std::string_view exchange, std::string_view tradingSymbol) {
    std::string key;
    key.reserve(exchange.size() + tradingSymbol.size() + 1);
    key.append(exchange.data(), exchange.size());
    key.push_back(':');
    key.append(tradingSymbol.data(), tradingSymbol.size());
    return key;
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
    const std::int64_t seconds = floorDiv(ns, kNanosecondsPerSecond);
    return formatDateDays(floorDiv(seconds, kSecondsPerDay));
}

std::int64_t parseDateToNs(std::string_view yyyyMmDd) noexcept {
    const auto days = parseYmd(yyyyMmDd);
    if (!days) return 0;
    return *days * kSecondsPerDay * kNanosecondsPerSecond;
}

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

    // Groww's bare candle timestamps are IST wall-clock values.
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

std::int64_t parseEpochMillis(std::string_view text) noexcept {
    text = trimField(text);
    if (text.empty()) return 0;
    char buffer[64];
    const std::size_t length = std::min(text.size(), sizeof(buffer) - 1);
    std::memcpy(buffer, text.data(), length);
    buffer[length] = '\0';
    char* end = nullptr;
    const double value = std::strtod(buffer, &end);
    if (end == buffer || !std::isfinite(value) || value <= 0.0) return 0;
    const double nanoseconds = value < 1.0e11 ? value * 1.0e9 : value * 1.0e6;
    if (nanoseconds > static_cast<double>(std::numeric_limits<std::int64_t>::max()))
        return 0;
    return static_cast<std::int64_t>(nanoseconds);
}

std::optional<Resolution> chooseResolution(std::int64_t requestedSeconds) noexcept {
    if (requestedSeconds < 60) return std::nullopt;

    struct Candidate {
        std::int64_t seconds;
        const char* name;
        int maxDays;
    };
    // Groww documents 30 / 90 / 180 days per request. A one-day margin keeps
    // inclusive end boundaries inside the published window.
    static constexpr Candidate kCandidates[] = {
        {60, "1minute", 29},
        {120, "2minute", 29},
        {180, "3minute", 29},
        {300, "5minute", 29},
        {600, "10minute", 89},
        {900, "15minute", 89},
        {1'800, "30minute", 89},
        {3'600, "1hour", 179},
        {14'400, "4hour", 179},
        {86'400, "1day", 179},
        {604'800, "1week", 179},
        {2'592'000, "1month", 179},
    };

    const Candidate* best = &kCandidates[0];
    for (const auto& candidate : kCandidates) {
        if (candidate.seconds <= requestedSeconds) best = &candidate;
    }

    Resolution resolution;
    resolution.intraday = best->seconds < 86'400;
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
    // The public dump may begin with a UTF-8 BOM.
    if (csv.size() >= 3 && static_cast<unsigned char>(csv[0]) == 0xEF &&
        static_cast<unsigned char>(csv[1]) == 0xBB &&
        static_cast<unsigned char>(csv[2]) == 0xBF)
        csv.remove_prefix(3);

    std::vector<std::string_view> fields;
    fields.reserve(24);

    int exchangeIndex = -1;
    int exchangeTokenIndex = -1;
    int tradingSymbolIndex = -1;
    int growwSymbolIndex = -1;
    int nameIndex = -1;
    int instrumentTypeIndex = -1;
    int segmentIndex = -1;
    int underlyingIndex = -1;
    int expiryIndex = -1;
    int strikeIndex = -1;
    int lotSizeIndex = -1;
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
                    if (upperAscii(trimField(fields[i])) == std::string(name))
                        return static_cast<int>(i);
                }
                return -1;
            };
            exchangeIndex = find("EXCHANGE");
            exchangeTokenIndex = find("EXCHANGE_TOKEN");
            tradingSymbolIndex = find("TRADING_SYMBOL");
            growwSymbolIndex = find("GROWW_SYMBOL");
            nameIndex = find("NAME");
            instrumentTypeIndex = find("INSTRUMENT_TYPE");
            segmentIndex = find("SEGMENT");
            underlyingIndex = find("UNDERLYING_SYMBOL");
            expiryIndex = find("EXPIRY_DATE");
            strikeIndex = find("STRIKE_PRICE");
            lotSizeIndex = find("LOT_SIZE");
            if (exchangeIndex < 0 || tradingSymbolIndex < 0 || growwSymbolIndex < 0)
                return false;
            continue;
        }

        const auto field = [&](int index) -> std::string_view {
            if (index < 0 || static_cast<std::size_t>(index) >= fields.size())
                return {};
            return fields[static_cast<std::size_t>(index)];
        };

        const std::string exchange = canonicalExchange(field(exchangeIndex));
        const std::string tradingSymbol = upperAscii(trimField(field(tradingSymbolIndex)));
        const std::string growwSymbol = trimField(field(growwSymbolIndex)).empty()
            ? std::string{}
            : std::string(trimField(field(growwSymbolIndex)));
        if (exchange.empty() || tradingSymbol.empty() || growwSymbol.empty()) continue;

        std::string instrumentType =
            upperAscii(trimField(field(instrumentTypeIndex)));
        if (instrumentType == "FUTURE") instrumentType = "FUT";
        if (instrumentType == "OPTION" || instrumentType == "OPT") {
            // Groww uses CE/PE directly; keep unknown option rows out.
            continue;
        }
        const bool isOption = instrumentType == "CE" || instrumentType == "PE";
        const bool isFuture = instrumentType == "FUT";
        const bool isIndex = instrumentType == "IDX" || instrumentType == "INDEX" ||
                             instrumentType == "INDICES";
        if (!isOption && !isFuture && !isIndex && instrumentType != "EQ") continue;

        const std::string segment =
            upperAscii(trimField(field(segmentIndex)));
        const bool derivativeSegment =
            isOption || isFuture || segment == "FNO" || segment == "FNO_FUT" ||
            segment == "FNO_OPT" || segment == "NFO" || segment == "BFO";

        InstrumentRecord record;
        record.exchange = exchange;
        record.segment = derivativeSegment ? "FNO" : "CASH";
        record.instrumentType = instrumentType;
        record.growwSymbol = growwSymbol;
        record.tradingSymbol = tradingSymbol;
        record.exchangeToken =
            upperAscii(trimField(field(exchangeTokenIndex)));
        record.isOption = isOption;
        record.isFuture = isFuture;
        record.isIndex = isIndex;
        record.expiryNs = parseDateToNs(field(expiryIndex));
        record.strike = isOption ? parseNumber(field(strikeIndex), 0.0) : 0.0;
        record.right = instrumentType == "PE" ? vc::OptionRight::Put
                                              : vc::OptionRight::Call;
        if (isOption && (record.strike <= 0.0 || record.expiryNs <= 0)) continue;

        const std::string displayName = trimField(field(nameIndex)).empty()
            ? tradingSymbol
            : std::string(trimField(field(nameIndex)));
        if (isOption || isFuture) {
            record.underlyingCode = inferUnderlying(growwSymbol, field(underlyingIndex));
        } else if (isIndex) {
            record.underlyingCode = underlyingCode(displayName);
        } else {
            record.underlyingCode = underlyingCode(tradingSymbol);
        }

        const double lotSize = parseNumber(field(lotSizeIndex), 1.0);

        record.instrument.id = growwSymbol;
        record.instrument.name = displayName;
        record.instrument.symbol = tradingSymbol;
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
    if (startsWith(text, "NSE-") || startsWith(text, "BSE-")) {
        text.remove_prefix(4);
        if (const auto dash = text.find('-'); dash != std::string_view::npos)
            text = text.substr(0, dash);
    }

    std::string code;
    code.reserve(text.size());
    for (const unsigned char ch : text) {
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == '-' ||
            ch == '_')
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

    if (code == "NIFTY50" || code == "NIFTYFIFTY" || code == "NIFTY")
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

} // namespace vc::brokers::groww
