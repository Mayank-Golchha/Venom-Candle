#pragma once

#include <nlohmann/json.hpp>

#include <optional>
#include <string>
#include <vector>

namespace stockdata {

using json = nlohmann::json;

// ---------------------------------------------------------------------------
// String / number helpers
// ---------------------------------------------------------------------------

std::string trim(const std::string& s);
std::string toUpper(std::string s);
std::string toLower(std::string s);
bool startsWith(const std::string& s, const std::string& prefix);
std::string stripBom(const std::string& s);

/// Parse a numeric value that may be a JSON number or a string such as "1,74,668.00".
/// Returns nullopt for null/missing/empty/"-"/"NA" and non-finite values.
std::optional<double> parseNumber(const std::string& raw);
std::optional<double> jsonNumber(const json& j);

/// Optional string field: null/missing/""/"None"/"NoneType"/"NA" -> nullopt.
std::optional<std::string> jsonOptString(const json& j, const char* key);
/// String field with default for missing values.
std::string jsonString(const json& j, const char* key, const std::string& def = std::string());
std::optional<double> jsonOptDouble(const json& j, const char* key);
std::optional<long long> jsonOptInt(const json& j, const char* key);
bool jsonOptBool(const json& j, const char* key, bool def = false);
/// Raw JSON value rendered compactly (empty string when missing).
std::string jsonRaw(const json& j, const char* key);

/// Strict JSON parse (BOM tolerated). Never throws.
bool parseJson(const std::string& body, json& out, std::string& error);

// ---------------------------------------------------------------------------
// Date helpers (ISO YYYY-MM-DD internally)
// ---------------------------------------------------------------------------

bool isIsoDate(const std::string& s);
/// Parses "DD-MMM-YYYY" (month case-insensitive), "DD-MM-YYYY", "YYYY-MM-DD[ ...]", "DD-MMM-YY".
std::optional<std::string> normalizeDate(const std::string& raw);
/// ISO date -> "DD-MM-YYYY" for NSE query parameters.
std::string toNseDate(const std::string& isoDate);
/// Adds days to an ISO date (civil calendar, no timezone).
std::string addDays(const std::string& isoDate, int days);
/// Days since 1970-01-01 (may be negative). nullopt for invalid input.
std::optional<long long> epochDay(const std::string& isoDate);
std::optional<std::string> fromEpochDay(long long days);
/// 0 = Sunday ... 6 = Saturday. -1 for invalid input.
int weekday(const std::string& isoDate);
/// Current date in India (UTC+5:30), ISO format.
std::string todayIst();
std::string monthAbbrUpper(int month1to12);
std::string compactDate(const std::string& isoDate);       ///< YYYYMMDD
std::string legacyBhavFileName(const std::string& isoDate); ///< cmDDMMMYYYYbhav.csv.zip
/// Inclusive weekday count between two ISO dates, inclusive.
int weekdaysBetweenInclusive(const std::string& fromIso, const std::string& toIso);

/// Percent-encodes a query parameter value (RFC 3986 unreserved characters kept).
std::string urlEncode(const std::string& value);

// ---------------------------------------------------------------------------
// CSV helpers
// ---------------------------------------------------------------------------

std::vector<std::string> parseCsvLine(const std::string& line);
/// Splits CSV text into logical records (handles embedded newlines inside quotes) and header mapping.
struct CsvRow {
    std::vector<std::string> cells;
};
std::vector<std::vector<std::string>> parseCsv(const std::string& text);

}  // namespace stockdata
