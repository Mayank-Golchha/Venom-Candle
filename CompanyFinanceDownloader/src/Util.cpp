#include "stockdata/Util.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <iomanip>
#include <sstream>

namespace stockdata {

std::string trim(const std::string& s) {
    std::size_t b = 0;
    std::size_t e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

std::string toUpper(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return s;
}

std::string toLower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

bool startsWith(const std::string& s, const std::string& prefix) {
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

std::string stripBom(const std::string& s) {
    if (s.size() >= 3 && static_cast<unsigned char>(s[0]) == 0xEF && static_cast<unsigned char>(s[1]) == 0xBB &&
        static_cast<unsigned char>(s[2]) == 0xBF) {
        return s.substr(3);
    }
    return s;
}

std::optional<double> parseNumber(const std::string& raw) {
    const std::string s = trim(raw);
    if (s.empty()) return std::nullopt;
    const std::string u = toUpper(s);
    if (u == "-" || u == "NA" || u == "N/A" || u == "NULL" || u == "NONE" || u == "NIL") return std::nullopt;
    std::string cleaned;
    cleaned.reserve(s.size());
    for (unsigned char c : s) {
        if (c == ',' || c == ' ' || c == '\t' || c == '$') continue;
        if (c >= 0x80) continue;  // skip UTF-8 currency symbols such as the rupee sign
        cleaned.push_back(static_cast<char>(c));
    }
    if (cleaned.empty() || cleaned == "-" || cleaned == "+") return std::nullopt;
    try {
        std::size_t pos = 0;
        const double value = std::stod(cleaned, &pos);
        if (pos != cleaned.size() || !std::isfinite(value)) return std::nullopt;
        return value;
    } catch (...) {
        return std::nullopt;
    }
}

std::optional<double> jsonNumber(const json& j) {
    if (j.is_number()) {
        const double v = j.get<double>();
        if (std::isfinite(v)) return v;
        return std::nullopt;
    }
    if (j.is_string()) return parseNumber(j.get<std::string>());
    return std::nullopt;
}

std::optional<std::string> jsonOptString(const json& j, const char* key) {
    if (!j.is_object()) return std::nullopt;
    auto it = j.find(key);
    if (it == j.end() || it->is_null()) return std::nullopt;
    std::string value;
    if (it->is_string()) {
        value = trim(it->get<std::string>());
    } else if (it->is_number_integer()) {
        value = std::to_string(it->get<long long>());
    } else if (it->is_number_unsigned()) {
        value = std::to_string(it->get<unsigned long long>());
    } else if (it->is_number_float()) {
        value = it->dump();
    } else if (it->is_boolean()) {
        value = it->get<bool>() ? "true" : "false";
    } else {
        return std::nullopt;
    }
    if (value.empty() || value == "None" || value == "NoneType" || value == "NA" || value == "null") return std::nullopt;
    return value;
}

std::string jsonString(const json& j, const char* key, const std::string& def) {
    auto v = jsonOptString(j, key);
    return v ? *v : def;
}

std::optional<double> jsonOptDouble(const json& j, const char* key) {
    if (!j.is_object()) return std::nullopt;
    auto it = j.find(key);
    if (it == j.end()) return std::nullopt;
    return jsonNumber(*it);
}

std::optional<long long> jsonOptInt(const json& j, const char* key) {
    auto d = jsonOptDouble(j, key);
    if (!d) return std::nullopt;
    return static_cast<long long>(std::llround(*d));
}

bool jsonOptBool(const json& j, const char* key, bool def) {
    if (!j.is_object()) return def;
    auto it = j.find(key);
    if (it == j.end() || it->is_null()) return def;
    if (it->is_boolean()) return it->get<bool>();
    if (it->is_string()) {
        const std::string v = toLower(trim(it->get<std::string>()));
        if (v == "true" || v == "y" || v == "yes" || v == "1") return true;
        if (v == "false" || v == "n" || v == "no" || v == "0") return false;
    }
    if (it->is_number()) return it->get<double>() != 0.0;
    return def;
}

std::string jsonRaw(const json& j, const char* key) {
    if (!j.is_object()) return "";
    auto it = j.find(key);
    if (it == j.end() || it->is_null()) return "";
    if (it->is_string()) return it->get<std::string>();
    return it->dump();
}

bool parseJson(const std::string& body, json& out, std::string& error) {
    error.clear();
    if (trim(body).empty()) {
        error = "empty response body";
        return false;
    }
    try {
        out = json::parse(stripBom(body));
        return true;
    } catch (const std::exception& e) {
        error = std::string("invalid JSON: ") + e.what();
        return false;
    }
}

// ---------------------------------------------------------------------------
// Dates
// ---------------------------------------------------------------------------

namespace {

bool isLeap(int y) { return (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0); }

int daysInMonth(int y, int m) {
    static const int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m < 1 || m > 12) return 0;
    if (m == 2 && isLeap(y)) return 29;
    return days[m - 1];
}

int monthFromName(const std::string& name) {
    static const char* months[] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
    const std::string u = toUpper(name);
    for (int i = 0; i < 12; ++i) {
        if (u == months[i]) return i + 1;
    }
    return 0;
}

std::string formatIso(int y, int m, int d) {
    if (y < 100) y += (y >= 70 ? 1900 : 2000);
    if (m < 1 || m > 12 || d < 1 || d > daysInMonth(y, m)) return std::string();
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d", y, m, d);
    return std::string(buf);
}

// Howard Hinnant's days_from_civil / civil_from_days (public domain algorithm).
long long daysFromCivil(int y, unsigned m, unsigned d) {
    y -= m <= 2;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return static_cast<long long>(era) * 146097 + static_cast<long long>(doe) - 719468;
}

void civilFromDays(long long z, int& y, int& m, int& d) {
    z += 719468;
    const long long era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const long long yy = static_cast<long long>(yoe) + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    d = static_cast<int>(doy - (153 * mp + 2) / 5 + 1);
    m = static_cast<int>(mp < 10 ? mp + 3 : mp - 9);
    y = static_cast<int>(yy + (m <= 2));
}

}  // namespace

bool isIsoDate(const std::string& s) {
    if (s.size() != 10 || s[4] != '-' || s[7] != '-') return false;
    return epochDay(s).has_value();
}

std::optional<long long> epochDay(const std::string& isoDate) {
    if (isoDate.size() != 10 || isoDate[4] != '-' || isoDate[7] != '-') return std::nullopt;
    for (int i = 0; i < 10; ++i) {
        if (i == 4 || i == 7) continue;
        if (!std::isdigit(static_cast<unsigned char>(isoDate[i]))) return std::nullopt;
    }
    const int y = std::stoi(isoDate.substr(0, 4));
    const int m = std::stoi(isoDate.substr(5, 2));
    const int d = std::stoi(isoDate.substr(8, 2));
    if (y < 1900 || y > 2200 || m < 1 || m > 12 || d < 1 || d > daysInMonth(y, m)) return std::nullopt;
    return daysFromCivil(y, static_cast<unsigned>(m), static_cast<unsigned>(d));
}

std::optional<std::string> fromEpochDay(long long days) {
    int y = 0, m = 0, d = 0;
    civilFromDays(days, y, m, d);
    return formatIso(y, m, d);
}

std::optional<std::string> normalizeDate(const std::string& raw) {
    const std::string s = trim(stripBom(raw));
    if (s.empty()) return std::nullopt;
    // ISO date or ISO datetime prefix.
    if (s.size() >= 10 && s[4] == '-' && s[7] == '-' && isIsoDate(s.substr(0, 10))) return s.substr(0, 10);
    // Split on '-' or '/' : DD-MMM-YYYY, DD-MM-YYYY, DD-MMM-YY
    char sep = 0;
    if (s.find('-') != std::string::npos) sep = '-';
    else if (s.find('/') != std::string::npos) sep = '/';
    if (sep != 0) {
        const std::size_t p1 = s.find(sep);
        const std::size_t p2 = s.find(sep, p1 + 1);
        if (p1 != std::string::npos && p2 != std::string::npos) {
            const std::string a = s.substr(0, p1);
            const std::string b = s.substr(p1 + 1, p2 - p1 - 1);
            std::string c = s.substr(p2 + 1);
            // Trim time part if present ("30-SEP-2026 00:00:00").
            const std::size_t sp = c.find_first_of(" T");
            if (sp != std::string::npos) c = c.substr(0, sp);
            if (a.size() <= 2 && !b.empty() && !c.empty()) {
                const int d = std::atoi(a.c_str());
                int m = 0;
                if (std::isdigit(static_cast<unsigned char>(b[0]))) m = std::atoi(b.c_str());
                else m = monthFromName(b);
                const int y = std::atoi(c.c_str());
                if (d > 0 && m > 0 && y > 0) {
                    const std::string iso = formatIso(y, m, d);
                    if (!iso.empty()) return iso;
                }
            }
        }
    }
    // DDMMMYYYY compact (e.g. 30SEP2026)
    if (s.size() == 9 && std::isdigit(static_cast<unsigned char>(s[0])) && std::isdigit(static_cast<unsigned char>(s[1]))) {
        const int d = std::atoi(s.substr(0, 2).c_str());
        const int m = monthFromName(s.substr(2, 3));
        const int y = std::atoi(s.substr(5, 4).c_str());
        if (d > 0 && m > 0 && y > 0) {
            const std::string iso = formatIso(y, m, d);
            if (!iso.empty()) return iso;
        }
    }
    return std::nullopt;
}

std::string toNseDate(const std::string& isoDate) {
    auto e = epochDay(isoDate);
    if (!e) return isoDate;
    int y = 0, m = 0, d = 0;
    civilFromDays(*e, y, m, d);
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%02d-%02d-%04d", d, m, y);
    return std::string(buf);
}

std::string addDays(const std::string& isoDate, int days) {
    auto e = epochDay(isoDate);
    if (!e) return isoDate;
    return fromEpochDay(*e + days).value_or(isoDate);
}

int weekday(const std::string& isoDate) {
    auto e = epochDay(isoDate);
    if (!e) return -1;
    // 1970-01-01 was a Thursday (4).
    int w = static_cast<int>(((*e % 7) + 11) % 7);  // ((e + 4) % 7 + 7) % 7
    return w;
}

std::string todayIst() {
    // IST = UTC + 5:30
    const long long nowSec = static_cast<long long>(std::time(nullptr));
    const long long istSec = nowSec + 5 * 3600 + 1800;
    const long long days = (istSec >= 0 ? istSec : istSec - 86399) / 86400;
    return fromEpochDay(days).value_or("1970-01-01");
}

std::string monthAbbrUpper(int month1to12) {
    static const char* months[] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};
    if (month1to12 < 1 || month1to12 > 12) return "JAN";
    return months[month1to12 - 1];
}

std::string compactDate(const std::string& isoDate) {
    std::string out;
    for (char c : isoDate) {
        if (std::isdigit(static_cast<unsigned char>(c))) out.push_back(c);
    }
    return out;
}

std::string legacyBhavFileName(const std::string& isoDate) {
    auto e = epochDay(isoDate);
    if (!e) return std::string();
    int y = 0, m = 0, d = 0;
    civilFromDays(*e, y, m, d);
    char buf[64];
    std::snprintf(buf, sizeof(buf), "cm%02d%s%04dbhav.csv.zip", d, monthAbbrUpper(m).c_str(), y);
    return std::string(buf);
}

int weekdaysBetweenInclusive(const std::string& fromIso, const std::string& toIso) {
    auto a = epochDay(fromIso);
    auto b = epochDay(toIso);
    if (!a || !b || *b < *a) return 0;
    int count = 0;
    for (long long d = *a; d <= *b; ++d) {
        const int w = static_cast<int>((((d + 4) % 7) + 7) % 7);
        if (w != 0 && w != 6) ++count;
    }
    return count;
}

std::string urlEncode(const std::string& value) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    out.reserve(value.size() + 8);
    for (unsigned char c : value) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(hex[c >> 4]);
            out.push_back(hex[c & 0x0F]);
        }
    }
    return out;
}

// ---------------------------------------------------------------------------
// CSV
// ---------------------------------------------------------------------------

std::vector<std::string> parseCsvLine(const std::string& line) {
    std::vector<std::string> cells;
    std::string current;
    bool inQuotes = false;
    for (std::size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (inQuotes) {
            if (c == '"') {
                if (i + 1 < line.size() && line[i + 1] == '"') {
                    current.push_back('"');
                    ++i;
                } else {
                    inQuotes = false;
                }
            } else {
                current.push_back(c);
            }
        } else if (c == '"') {
            inQuotes = true;
        } else if (c == ',') {
            cells.push_back(trim(current));
            current.clear();
        } else {
            current.push_back(c);
        }
    }
    cells.push_back(trim(current));
    return cells;
}

std::vector<std::vector<std::string>> parseCsv(const std::string& text) {
    std::vector<std::vector<std::string>> rows;
    std::vector<std::string> cells;
    std::string current;
    bool inQuotes = false;
    std::string clean = stripBom(text);
    bool anyInRow = false;
    auto pushCell = [&]() {
        cells.push_back(trim(current));
        current.clear();
        anyInRow = true;
    };
    auto endRow = [&]() {
        if (anyInRow || !cells.empty()) {
            cells.push_back(trim(current));
            rows.push_back(cells);
        }
        cells.clear();
        current.clear();
        anyInRow = false;
    };
    for (std::size_t i = 0; i < clean.size(); ++i) {
        const char c = clean[i];
        if (inQuotes) {
            if (c == '"') {
                if (i + 1 < clean.size() && clean[i + 1] == '"') {
                    current.push_back('"');
                    ++i;
                } else {
                    inQuotes = false;
                }
            } else {
                current.push_back(c);
            }
        } else if (c == '"') {
            inQuotes = true;
            anyInRow = true;
        } else if (c == ',') {
            pushCell();
        } else if (c == '\r') {
            // handled at \n
        } else if (c == '\n') {
            endRow();
        } else {
            current.push_back(c);
            anyInRow = true;
        }
    }
    if (anyInRow || !current.empty() || !cells.empty()) {
        cells.push_back(trim(current));
        rows.push_back(cells);
    }
    return rows;
}

}  // namespace stockdata
