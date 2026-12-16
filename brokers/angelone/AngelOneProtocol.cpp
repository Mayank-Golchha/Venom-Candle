#include "AngelOneProtocol.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstring>

namespace vc::brokers::angelone {

namespace {

std::string upper(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
    return out;
}

bool parseInt(std::string_view s, long long& out) noexcept {
    if (s.empty()) return false;
    // Trim surrounding whitespace.
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    if (s.empty()) return false;
    const char* begin = s.data();
    const char* end = s.data() + s.size();
    auto res = std::from_chars(begin, end, out);
    return res.ec == std::errc{} && res.ptr == end;
}

constexpr std::array<const char*, 12> kMonthNames = {
    "JAN", "FEB", "MAR", "APR", "MAY", "JUN",
    "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};

int monthFromName(std::string_view name) noexcept {
    if (name.size() < 3) return 0;
    std::array<char, 3> key{};
    for (int i = 0; i < 3; ++i) key[i] = static_cast<char>(std::toupper(static_cast<unsigned char>(name[i])));
    for (int m = 0; m < 12; ++m)
        if (key[0] == kMonthNames[m][0] && key[1] == kMonthNames[m][1] && key[2] == kMonthNames[m][2])
            return m + 1;
    return 0;
}

std::string monthName(int month) {
    if (month < 1 || month > 12) return "JAN";
    return kMonthNames[static_cast<std::size_t>(month - 1)];
}

std::string pad2(unsigned v) {
    std::string s = std::to_string(v);
    if (s.size() < 2) s.insert(s.begin(), '0');
    return s;
}

// Read a little-endian unsigned integer of `n` bytes (1..8) at `offset`.
// Caller guarantees bounds.
std::uint64_t readLeUint(std::span<const std::byte> data, std::size_t offset, std::size_t n) noexcept {
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < n; ++i)
        value |= static_cast<std::uint64_t>(data[offset + i]) << (8u * i);
    return value;
}

std::int64_t readLeInt(std::span<const std::byte> data, std::size_t offset, std::size_t n) noexcept {
    const std::uint64_t raw = readLeUint(data, offset, n);
    if (n < 8) {
        const std::uint64_t signBit = 1ull << (n * 8 - 1);
        if (raw & signBit) {
            // Sign-extend.
            const std::uint64_t mask = ~0ull << (n * 8);
            return static_cast<std::int64_t>(raw | mask);
        }
    }
    return static_cast<std::int64_t>(raw);
}

double readLeDouble(std::span<const std::byte> data, std::size_t offset) noexcept {
    const std::uint64_t bits = readLeUint(data, offset, 8);
    double value;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

} // namespace

// ---------------------------------------------------------------------------
// Exchange mapping
// ---------------------------------------------------------------------------

ExchangeInfo exchangeInfo(std::string_view exchange) noexcept {
    std::string e = upper(exchange);
    // Trim whitespace.
    auto notSpace = [](unsigned char c) { return !std::isspace(c); };
    e.erase(e.begin(), std::find_if(e.begin(), e.end(), notSpace));
    e.erase(std::find_if(e.rbegin(), e.rend(), notSpace).base(), e.end());

    // Numeric ws type passthrough.
    if (!e.empty() && std::all_of(e.begin(), e.end(), [](unsigned char c) { return std::isdigit(c); })) {
        long long n = 0;
        if (parseInt(e, n)) {
            ExchangeInfo info;
            info.webSocketType = static_cast<int>(n);
            switch (n) {
                case 2: info.restSegment = "NFO"; break;
                case 3: info.restSegment = "BSE"; break;
                case 4: info.restSegment = "BFO"; break;
                case 5: info.restSegment = "MCX"; break;
                case 7: info.restSegment = "NCX"; break;
                case 13: info.restSegment = "CDE"; break;
                default: info.restSegment = "NSE"; break;
            }
            return info;
        }
    }

    // Aliases.
    if (e == "BOM" || e == "BSE_CM" || e == "BSECM") e = "BSE";
    else if (e == "NSE_CM" || e == "NSECM" || e == "NSE_EQ" || e == "NSEEQ") e = "NSE";
    else if (e == "NSE_FO" || e == "NSEFO" || e == "NFO_FO" || e == "NFO") e = "NFO";
    else if (e == "BSE_FO" || e == "BSEFO" || e == "BFO") e = "BFO";
    else if (e == "MCX_FO" || e == "MCXFO" || e == "MCX") e = "MCX";
    else if (e == "NCX_FO" || e == "NCXFO" || e == "NCX" || e == "CDS" || e == "CUR" || e == "NSE_CD") e = "NCX";
    else if (e == "CDE_FO" || e == "CDEFO" || e == "CDE" || e == "BSE_CD") e = "CDE";

    ExchangeInfo info;
    if (e == "NFO") { info.webSocketType = 2; info.restSegment = "NFO"; }
    else if (e == "BSE") { info.webSocketType = 3; info.restSegment = "BSE"; }
    else if (e == "BFO") { info.webSocketType = 4; info.restSegment = "BFO"; }
    else if (e == "MCX") { info.webSocketType = 5; info.restSegment = "MCX"; }
    else if (e == "NCX") { info.webSocketType = 7; info.restSegment = "NCX"; }
    else if (e == "CDE") { info.webSocketType = 13; info.restSegment = "CDE"; }
    else { info.webSocketType = 1; info.restSegment = "NSE"; }
    return info;
}

std::string canonicalExchange(std::string_view exchange) noexcept {
    return exchangeInfo(exchange).restSegment;
}

double priceScaleForExchangeType(int webSocketType) noexcept {
    // Official WebSocket2 note: currencies divide by 10000000.0; others by 100.
    if (webSocketType == 7 || webSocketType == 13) return 10000000.0;
    return 100.0;
}

// ---------------------------------------------------------------------------
// Time
// ---------------------------------------------------------------------------

std::int64_t daysFromCivil(int year, unsigned month, unsigned day) noexcept {
    // Howard Hinnant, public domain.
    int y = year;
    unsigned m = month;
    unsigned d = day;
    y -= m <= 2;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);              // [0, 399]
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;    // [0, 365]
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;             // [0, 146096]
    return static_cast<std::int64_t>(era) * 146097 + static_cast<std::int64_t>(doe) - 719468;
}

void civilFromDays(std::int64_t z, int& year, unsigned& month, unsigned& day) noexcept {
    // Howard Hinnant, public domain.
    z += 719468;
    const std::int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z - era * 146097);           // [0, 146096]
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int y = static_cast<int>(yoe) + static_cast<int>(era) * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    day = doy - (153 * mp + 2) / 5 + 1;
    month = mp < 10 ? mp + 3 : mp - 9;
    year = y + (month <= 2);
}

std::optional<std::int64_t> parseTimestampNs(std::string_view text, std::int64_t defaultOffsetMinutes) noexcept {
    // Trim.
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.remove_prefix(1);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.remove_suffix(1);
    if (text.empty()) return std::nullopt;

    // Split zone suffix.
    std::int64_t offsetMinutes = defaultOffsetMinutes;
    bool hasZone = false;
    std::string_view body = text;
    if (body.back() == 'Z' || body.back() == 'z') {
        hasZone = true; offsetMinutes = 0; body.remove_suffix(1);
    } else {
        // Look for +/-HH:MM or +/-HHMM or +/-HH after the time part.
        // Search from position 8 (after date) to avoid matching date hyphens.
        const std::size_t startSearch = body.size() > 8 ? 8 : 0;
        std::size_t zonePos = std::string_view::npos;
        for (std::size_t i = body.size(); i-- > startSearch;) {
            if (body[i] == '+' || body[i] == '-') { zonePos = i; break; }
        }
        if (zonePos != std::string_view::npos) {
            std::string_view zone = body.substr(zonePos + 1);
            int sign = body[zonePos] == '+' ? 1 : -1;
            body = body.substr(0, zonePos);
            long long hh = 0, mm = 0;
            // forms: HH, HHMM, HH:MM
            std::size_t colon = zone.find(':');
            if (colon != std::string_view::npos) {
                if (!parseInt(zone.substr(0, colon), hh)) return std::nullopt;
                if (!parseInt(zone.substr(colon + 1), mm)) return std::nullopt;
            } else if (zone.size() > 2) {
                if (!parseInt(zone.substr(0, zone.size() - 2), hh)) return std::nullopt;
                if (!parseInt(zone.substr(zone.size() - 2), mm)) return std::nullopt;
            } else {
                if (!parseInt(zone, hh)) return std::nullopt;
            }
            offsetMinutes = sign * (hh * 60 + mm);
            hasZone = true;
        }
    }
    (void)hasZone;

    // Date part.
    std::string_view datePart = body;
    std::string_view timePart;
    std::size_t timePos = body.find('T');
    if (timePos == std::string_view::npos) timePos = body.find(' ');
    if (timePos != std::string_view::npos) {
        datePart = body.substr(0, timePos);
        timePart = body.substr(timePos + 1);
    }

    // Date: YYYY-MM-DD
    int year = 1970; unsigned month = 1; unsigned day = 1;
    {
        std::size_t p1 = datePart.find('-');
        if (p1 == std::string_view::npos) return std::nullopt;
        std::size_t p2 = datePart.find('-', p1 + 1);
        if (p2 == std::string_view::npos) return std::nullopt;
        long long y = 0, m = 0, d = 0;
        if (!parseInt(datePart.substr(0, p1), y)) return std::nullopt;
        if (!parseInt(datePart.substr(p1 + 1, p2 - p1 - 1), m)) return std::nullopt;
        if (!parseInt(datePart.substr(p2 + 1), d)) return std::nullopt;
        year = static_cast<int>(y); month = static_cast<unsigned>(m); day = static_cast<unsigned>(d);
    }
    if (month < 1 || month > 12 || day < 1 || day > 31) return std::nullopt;

    // Time: HH:MM[:SS[.frac]] (also allow HHMMSS). Optional trailing frac.
    long long hh = 0, mm = 0, ss = 0;
    std::int64_t fracNs = 0;
    if (!timePart.empty()) {
        // Trim any trailing whitespace.
        while (!timePart.empty() && std::isspace(static_cast<unsigned char>(timePart.back()))) timePart.remove_suffix(1);
        std::string_view frac;
        std::size_t dot = timePart.find('.');
        std::string_view hms = timePart;
        if (dot != std::string_view::npos) { hms = timePart.substr(0, dot); frac = timePart.substr(dot + 1); }
        if (!frac.empty()) {
            // fractional seconds -> ns (truncate beyond 9 digits).
            std::int64_t scale = 100'000'000;
            for (char c : frac) {
                if (!std::isdigit(static_cast<unsigned char>(c))) break;
                if (scale >= 1) { fracNs += (c - '0') * scale; scale /= 10; }
            }
        }
        if (hms.find(':') != std::string_view::npos) {
            std::size_t c1 = hms.find(':');
            std::size_t c2 = hms.find(':', c1 + 1);
            if (!parseInt(hms.substr(0, c1), hh)) return std::nullopt;
            if (!parseInt(hms.substr(c1 + 1, c2 == std::string_view::npos ? c2 : c2 - c1 - 1), mm)) return std::nullopt;
            if (c2 != std::string_view::npos && !parseInt(hms.substr(c2 + 1), ss)) return std::nullopt;
        } else if (hms.size() >= 4) {
            // HHMMSS / HHMM
            if (!parseInt(hms.substr(0, 2), hh)) return std::nullopt;
            if (!parseInt(hms.substr(2, 2), mm)) return std::nullopt;
            if (hms.size() >= 6 && !parseInt(hms.substr(4, 2), ss)) return std::nullopt;
        } else if (!hms.empty()) {
            if (!parseInt(hms, hh)) return std::nullopt;
        }
    }
    if (hh < 0 || hh > 24 || mm < 0 || mm > 59 || ss < 0 || ss > 60) return std::nullopt;

    const std::int64_t days = daysFromCivil(year, month, day);
    const std::int64_t localSec = days * 86400 + hh * 3600 + mm * 60 + ss;
    const std::int64_t utcSec = localSec - offsetMinutes * 60;
    return utcSec * kNsPerSecond + fracNs;
}

std::string formatIstDateTime(std::int64_t epochNs) {
    const std::int64_t istSec = epochNs / kNsPerSecond + kIstOffsetMinutes * 60;
    const std::int64_t days = istSec >= 0 ? istSec / 86400 : (istSec - 86399) / 86400;
    const std::int64_t secsOfDay = istSec - days * 86400;
    int year; unsigned month; unsigned day;
    civilFromDays(days, year, month, day);
    const unsigned hh = static_cast<unsigned>(secsOfDay / 3600);
    const unsigned mm = static_cast<unsigned>((secsOfDay % 3600) / 60);
    std::string out;
    out.reserve(16);
    out += std::to_string(year); out.push_back('-');
    out += pad2(month); out.push_back('-'); out += pad2(day); out.push_back(' ');
    out += pad2(hh); out.push_back(':'); out += pad2(mm);
    return out;
}

std::string formatUtcIso(std::int64_t epochNs) {
    const std::int64_t utcSec = epochNs / kNsPerSecond;
    const std::int64_t days = utcSec >= 0 ? utcSec / 86400 : (utcSec - 86399) / 86400;
    const std::int64_t secsOfDay = utcSec - days * 86400;
    int year; unsigned month; unsigned day;
    civilFromDays(days, year, month, day);
    std::string out;
    out += std::to_string(year); out.push_back('-'); out += pad2(month); out.push_back('-'); out += pad2(day);
    out.push_back('T'); out += pad2(static_cast<unsigned>(secsOfDay / 3600)); out.push_back(':');
    out += pad2(static_cast<unsigned>((secsOfDay % 3600) / 60)); out.push_back(':');
    out += pad2(static_cast<unsigned>(secsOfDay % 60)); out.push_back('Z');
    return out;
}

// Expiry convention: 15:30 IST on expiry day == 10:00 UTC.
static std::optional<std::int64_t> expiryFromDate(int year, int month, int day) noexcept {
    if (month < 1 || month > 12 || day < 1 || day > 31) return std::nullopt;
    const std::int64_t days = daysFromCivil(year, static_cast<unsigned>(month), static_cast<unsigned>(day));
    // 15:30 IST -> 10:00 UTC
    const std::int64_t utcSec = days * 86400 + 10 * 3600;
    return utcSec * kNsPerSecond;
}

std::optional<std::int64_t> parseExpiryNs(std::string_view text) noexcept {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.remove_prefix(1);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.remove_suffix(1);
    if (text.empty()) return std::nullopt;

    // ISO "YYYY-MM-DD"
    if (text.find('-') != std::string_view::npos) {
        if (auto ns = parseTimestampNs(text, kIstOffsetMinutes)) {
            // Normalize to expiry convention: use calendar date in IST.
            const std::int64_t istSec = *ns / kNsPerSecond + kIstOffsetMinutes * 60;
            const std::int64_t days = istSec / 86400;
            int y; unsigned m; unsigned d; civilFromDays(days, y, m, d);
            return expiryFromDate(y, static_cast<int>(m), static_cast<int>(d));
        }
        return std::nullopt;
    }

    // Angel One "DDMMMYYYY" or "DDMMMYY"
    // DD = first 2 digits, MMM = next 3 letters, YYYY/YY = rest.
    if (text.size() < 7) return std::nullopt;
    if (!std::isdigit(static_cast<unsigned char>(text[0])) || !std::isdigit(static_cast<unsigned char>(text[1]))) return std::nullopt;
    long long day = (text[0] - '0') * 10 + (text[1] - '0');
    const int month = monthFromName(text.substr(2, 3));
    if (month == 0) return std::nullopt;
    std::string_view ypart = text.substr(5);
    long long year = 0;
    if (!parseInt(ypart, year)) return std::nullopt;
    if (ypart.size() <= 2) { // 2-digit year
        year += (year < 70 ? 2000 : 1900);
    }
    return expiryFromDate(static_cast<int>(year), month, static_cast<int>(day));
}

std::string formatExpiryAngelOne(std::int64_t expiryNs) {
    // calendar day in IST
    const std::int64_t istSec = expiryNs / kNsPerSecond + kIstOffsetMinutes * 60;
    const std::int64_t days = istSec / 86400;
    int y; unsigned m; unsigned d; civilFromDays(days, y, m, d);
    std::string out = pad2(d); out += monthName(static_cast<int>(m)); out += std::to_string(y);
    return out;
}

std::string formatExpiryShort(std::int64_t expiryNs) {
    const std::int64_t istSec = expiryNs / kNsPerSecond + kIstOffsetMinutes * 60;
    const std::int64_t days = istSec / 86400;
    int y; unsigned m; unsigned d; civilFromDays(days, y, m, d);
    std::string out = pad2(d); out += monthName(static_cast<int>(m));
    out += pad2(static_cast<unsigned>(y % 100));
    return out;
}

std::int64_t bucketStartNs(std::int64_t timestampNs, std::int64_t intervalNs) noexcept {
    if (intervalNs <= 0) return timestampNs;
    const std::int64_t q = timestampNs / intervalNs;
    const std::int64_t r = timestampNs % intervalNs;
    return ((r != 0 && ((r < 0) != (intervalNs < 0))) ? q - 1 : q) * intervalNs;
}

// ---------------------------------------------------------------------------
// Interval choice
// ---------------------------------------------------------------------------

std::optional<IntervalChoice> chooseCandleInterval(std::int64_t requestedSeconds) noexcept {
    if (requestedSeconds <= 0) return std::nullopt;
    // Exact native match.
    for (const auto& ci : kCandleIntervals)
        if (ci.seconds == requestedSeconds) return IntervalChoice{ci, true, requestedSeconds};
    if (requestedSeconds < kCandleIntervals.front().seconds) return std::nullopt; // finer than ONE_MINUTE
    // Finest native interval shorter than requested, preferring even divisors.
    const CandleInterval* best = nullptr;
    for (const auto& ci : kCandleIntervals) {
        if (ci.seconds >= requestedSeconds) break;
        if (!best) best = &ci;
        if (requestedSeconds % ci.seconds == 0) best = &ci; // keep latest divisor (largest since ascending)
    }
    if (!best) best = &kCandleIntervals.front();
    return IntervalChoice{*best, false, requestedSeconds};
}

// ---------------------------------------------------------------------------
// Option symbol parsing
// ---------------------------------------------------------------------------

bool isOptionInstrumentType(std::string_view t) noexcept {
    const auto eqi = [](char a, char b) {
        return std::toupper(static_cast<unsigned char>(a)) ==
               std::toupper(static_cast<unsigned char>(b));
    };
    if (t.size() == 2) {
        if (eqi(t[0], 'C') && eqi(t[1], 'E')) return true;
        if (eqi(t[0], 'P') && eqi(t[1], 'E')) return true;
    } else if (t.size() == 1) {
        if (eqi(t[0], 'C') || eqi(t[0], 'P')) return true;
    }
    // OPTIDX / OPTSTK / OPTFUT / OPTCUR ... (allocation-free prefix check)
    return t.size() >= 3 && eqi(t[0], 'O') && eqi(t[1], 'P') && eqi(t[2], 'T');
}

OptionSymbolInfo parseOptionSymbol(std::string_view symbol) noexcept {
    OptionSymbolInfo info;
    if (symbol.size() < 4) return info;
    std::string u = upper(symbol);

    // Right suffix.
    std::string rest;
    if (u.size() >= 2 && u.compare(u.size() - 2, 2, "CE") == 0) { info.right = vc::OptionRight::Call; rest = u.substr(0, u.size() - 2); }
    else if (u.size() >= 2 && u.compare(u.size() - 2, 2, "PE") == 0) { info.right = vc::OptionRight::Put; rest = u.substr(0, u.size() - 2); }
    else return info;
    if (rest.size() < 2) return info;

    // NSE F&O symbol: <UNDERLYING><DDMMMYY><STRIKE><CE|PE>
    // Locate the DDMMMYY expiry by its 3-letter month name, anchoring the
    // 2-digit day before it and 2-digit year + strike digits after it. This
    // avoids ambiguity between expiry-year digits and strike digits.
    bool expiryFound = false;
    std::size_t strikeStart = std::string::npos;
    for (std::size_t i = 2; i + 5 <= rest.size(); ++i) {
        if (std::isdigit(static_cast<unsigned char>(rest[i - 2])) && std::isdigit(static_cast<unsigned char>(rest[i - 1])) &&
            std::isdigit(static_cast<unsigned char>(rest[i + 3])) && std::isdigit(static_cast<unsigned char>(rest[i + 4]))) {
            int month = monthFromName(std::string_view(rest).substr(i, 3));
            if (month != 0) {
                const long long day = (rest[i - 2] - '0') * 10 + (rest[i - 1] - '0');
                const long long yy = (rest[i + 3] - '0') * 10 + (rest[i + 4] - '0');
                const int year = static_cast<int>(2000 + yy);
                info.expiryRaw = rest.substr(i - 2, 7);
                info.expiryNs = expiryFromDate(year, month, static_cast<int>(day));
                info.underlying = rest.substr(0, i - 2);
                strikeStart = i + 5;
                expiryFound = true;
                break;
            }
        }
    }

    // Strike: numeric (possibly '.') after expiry, or trailing numeric before CE/PE.
    std::size_t strikeEnd = rest.size();
    std::size_t strikeBegin = strikeEnd;
    const std::size_t searchFrom = (expiryFound && strikeStart != std::string::npos) ? strikeStart : 0;
    // trailing digit/dot run at end
    while (strikeBegin > searchFrom) {
        char c = rest[strikeBegin - 1];
        if (std::isdigit(static_cast<unsigned char>(c)) || c == '.') --strikeBegin; else break;
    }
    if (strikeBegin < strikeEnd) {
        bool anyDigit = false;
        for (std::size_t i = strikeBegin; i < strikeEnd; ++i)
            if (std::isdigit(static_cast<unsigned char>(rest[i]))) { anyDigit = true; break; }
        if (anyDigit) {
            try { info.strike = std::stod(rest.substr(strikeBegin, strikeEnd - strikeBegin)); } catch (...) { info.strike = 0.0; }
        }
    }

    if (!expiryFound) info.underlying = rest.substr(0, strikeBegin);
    info.isOption = true;
    return info;
}
// ---------------------------------------------------------------------------
// SmartStream V2 packet parsing
// ---------------------------------------------------------------------------

bool parseLivePacket(std::span<const std::byte> data, LivePacket& out) noexcept {
    out = LivePacket{};
    if (data.size() < kLivePacketMinSize) return false;

    const int mode = static_cast<int>(data[0]);
    const int exch = static_cast<int>(data[1]);
    // known modes 1..4
    if (mode < 1 || mode > 4) return false;

    out.subscriptionMode = mode;
    out.exchangeType = exch;

    // 25-byte null-padded token.
    std::size_t tokenLen = 0;
    const std::byte* tokenField = data.data() + 2;
    while (tokenLen < kLiveTokenFieldSize && tokenField[tokenLen] != std::byte{0}) ++tokenLen;
    out.token = std::string_view(reinterpret_cast<const char*>(tokenField), tokenLen);

    const double scale = priceScaleForExchangeType(exch);

    if (mode == kSubscriptionModeDepth20) {
        // Mode 4 layout (official SDK): 43-byte header then book; no LTP/seq.
        out.exchangeTimestampMs = readLeInt(data, 35, 8); // packet_received_time
        return true; // depth handled by parseDepth20Packet
    }

    out.sequenceNumber = readLeInt(data, 27, 8);
    out.exchangeTimestampMs = readLeInt(data, 35, 8);
    out.lastTradedPrice = static_cast<double>(readLeInt(data, 43, 8)) / scale; // int64 LE, paise
    out.hasLastTradedPrice = true;

    if (mode == kSubscriptionModeQuote || mode == kSubscriptionModeSnapQuote) {
        if (data.size() < kLivePacketQuoteSize) return true; // header valid; tolerate short
        out.lastTradedQuantity = readLeInt(data, 51, 8);
        out.hasLastTradedQuantity = true;
        out.averageTradedPrice = static_cast<double>(readLeInt(data, 59, 8)) / scale;
        out.volumeTradedToday = readLeInt(data, 67, 8);
        out.hasVolumeTraded = true;
        out.totalBuyQuantity = readLeDouble(data, 75);
        out.totalSellQuantity = readLeDouble(data, 83);
        out.openPrice = static_cast<double>(readLeInt(data, 91, 8)) / scale;
        out.highPrice = static_cast<double>(readLeInt(data, 99, 8)) / scale;
        out.lowPrice = static_cast<double>(readLeInt(data, 107, 8)) / scale;
        out.closePrice = static_cast<double>(readLeInt(data, 115, 8)) / scale;
        out.hasDayOhlc = true;
    }

    if (mode == kSubscriptionModeSnapQuote) {
        if (data.size() < kLivePacketSnapSize) return true; // tolerate short tail
        out.lastTradedTimestampMs = readLeInt(data, 123, 8);
        out.openInterest = readLeInt(data, 131, 8);
        out.hasOpenInterest = true;
        // 139..147 open-interest-change% dummy; skipped.
        // Best five (Section-2): 10 packets of 20 bytes at offset 147.
        constexpr std::size_t kBestFiveOffset = 147;
        constexpr std::size_t kBookPacketSize = 20;
        for (int i = 0; i < 10; ++i) {
            const std::size_t off = kBestFiveOffset + static_cast<std::size_t>(i) * kBookPacketSize;
            if (off + kBookPacketSize > data.size()) break;
            const int flag = static_cast<int>(readLeInt(data, off, 2));      // 1 buy, 0 sell
            BookLevel level;
            level.quantity = static_cast<double>(readLeInt(data, off + 2, 8));
            level.price = static_cast<double>(readLeInt(data, off + 10, 8)) / scale;
            level.orders = static_cast<int>(readLeInt(data, off + 18, 2));
            if (flag == 1) { // buy/bid
                if (out.bestBidCount < 5) out.bestBids[static_cast<std::size_t>(out.bestBidCount++)] = level;
            } else { // sell/ask
                if (out.bestAskCount < 5) out.bestAsks[static_cast<std::size_t>(out.bestAskCount++)] = level;
            }
        }
        out.hasBestFive = true;
        // 347..379 circuit + 52-week (mode 3); tolerate short.
        if (data.size() >= kLivePacketSnapSize) {
            out.upperCircuitLimit = static_cast<double>(readLeInt(data, 347, 8)) / scale;
            out.lowerCircuitLimit = static_cast<double>(readLeInt(data, 355, 8)) / scale;
            out.week52High = static_cast<double>(readLeInt(data, 363, 8)) / scale;
            out.week52Low = static_cast<double>(readLeInt(data, 371, 8)) / scale;
        }
    }
    return true;
}

std::size_t parseDepth20Packet(std::span<const std::byte> data, std::span<vc::MarketDepthLevel> out) noexcept {
    constexpr std::size_t kHeader = 43;
    constexpr std::size_t kBookPacket = 10;   // int32 qty, int32 price, int16 orders
    constexpr std::size_t kSide = 20 * kBookPacket; // 200
    if (data.size() < kHeader + 2 * kSide || out.empty()) return 0;
    const int exch = static_cast<int>(data[1]);
    const double scale = priceScaleForExchangeType(exch);

    // Build combined snapshot; collect bids and asks.
    // Bids section first (official SDK depth_20_buy_data then sell).
    struct Row { double price; double size; };
    // We emit one row per price; merge handled downstream. Simple approach:
    // append bids as {p,size,0}, asks as {p,0,size}.
    std::size_t n = 0;
    auto emit = [&](double price, double size, int orders, bool bid) {
        // Unused provider slots carry zero quantity. Skip them instead of
        // padding the published book to a fixed 20 levels.
        if (size <= 0.0 || n >= out.size()) return;
        vc::MarketDepthLevel level{};
        level.price = price;
        if (bid) {
            level.bidSize = size;
            level.bidOrders = orders;
        } else {
            level.askSize = size;
            level.askOrders = orders;
        }
        out[n++] = level;
    };
    for (int i = 0; i < 20; ++i) {
        const std::size_t b = kHeader + static_cast<std::size_t>(i) * kBookPacket;
        const std::int32_t qty = static_cast<std::int32_t>(readLeInt(data, b, 4));
        const std::int32_t price = static_cast<std::int32_t>(readLeInt(data, b + 4, 4));
        const int orders = static_cast<int>(readLeInt(data, b + 8, 2));
        emit(static_cast<double>(price) / scale, static_cast<double>(qty), orders, true);
    }
    for (int i = 0; i < 20; ++i) {
        const std::size_t b = kHeader + kSide + static_cast<std::size_t>(i) * kBookPacket;
        const std::int32_t qty = static_cast<std::int32_t>(readLeInt(data, b, 4));
        const std::int32_t price = static_cast<std::int32_t>(readLeInt(data, b + 4, 4));
        const int orders = static_cast<int>(readLeInt(data, b + 8, 2));
        emit(static_cast<double>(price) / scale, static_cast<double>(qty), orders, false);
    }
    return n;
}

void bestFiveToDepth(const LivePacket& packet, std::vector<vc::MarketDepthLevel>& out) {
    out.clear();
    out.reserve(static_cast<std::size_t>(packet.bestBidCount + packet.bestAskCount));
    for (int i = 0; i < packet.bestBidCount; ++i) {
        const BookLevel& b = packet.bestBids[static_cast<std::size_t>(i)];
        if (b.quantity <= 0.0) continue; // unused slot: never pad the book
        vc::MarketDepthLevel row{};
        row.price = b.price;
        row.bidSize = b.quantity;
        row.askSize = 0.0;
        row.bidOrders = b.orders;
        out.push_back(row);
    }
    for (int i = 0; i < packet.bestAskCount; ++i) {
        const BookLevel& a = packet.bestAsks[static_cast<std::size_t>(i)];
        if (a.quantity <= 0.0) continue; // unused slot: never pad the book
        vc::MarketDepthLevel row{};
        row.price = a.price;
        row.bidSize = 0.0;
        row.askSize = a.quantity;
        row.askOrders = a.orders;
        out.push_back(row);
    }
}

} // namespace vc::brokers::angelone
