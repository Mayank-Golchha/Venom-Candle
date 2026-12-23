#include "stockdata/NSEParsers.h"

#include <pugixml.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <map>
#include <set>
#include <sstream>
#include <unordered_map>

#include "stockdata/Util.h"

namespace stockdata::nse {

namespace {

void fail(DatasetMeta& meta, const std::string& error) {
    meta.status = DataStatus::Failed;
    meta.error = error;
    meta.recordCount = 0;
}

void finish(DatasetMeta& meta, std::size_t records) {
    meta.recordCount = records;
    meta.status = records > 0 ? DataStatus::Success : DataStatus::Empty;
}

const json& nullJson() {
    static const json kNull = json::object();
    return kNull;
}

const json& objField(const json& j, const char* key) {
    if (!j.is_object()) return nullJson();
    auto it = j.find(key);
    if (it == j.end() || it->is_null()) return nullJson();
    return *it;
}

/// Accepts either a bare JSON array or an object wrapping the array under `data`.
bool extractArray(const json& j, std::vector<json>& out, std::string& error) {
    if (j.is_array()) {
        out.assign(j.begin(), j.end());
        return true;
    }
    if (j.is_object()) {
        auto it = j.find("data");
        if (it != j.end() && it->is_array()) {
            out.assign(it->begin(), it->end());
            return true;
        }
    }
    error = "expected JSON array (or object with 'data' array)";
    return false;
}

std::optional<std::string> optIso(const json& j, const char* key) {
    auto raw = jsonOptString(j, key);
    if (!raw) return std::nullopt;
    return normalizeDate(*raw);
}

/// Normalizes "Consolidated"/"Standalone"/"Non-Consolidated" into a stable basis label.
std::string normalizeBasis(const std::string& raw) {
    const std::string l = toLower(raw);
    if (l.find("non-consolidated") != std::string::npos || l.find("standalone") != std::string::npos) return "Standalone";
    if (l.find("consolidated") != std::string::npos) return "Consolidated";
    return raw.empty() ? "Unknown" : raw;
}

std::string isoDateOrRaw(const std::string& raw) {
    if (raw.empty() || raw == "-") return std::string();
    auto iso = normalizeDate(raw);
    return iso ? *iso : raw;
}

std::string isoFromEpochMs(long long ms) {
    const std::time_t t = static_cast<std::time_t>(ms / 1000);
    std::tm tm{};
#if defined(_WIN32)
    gmtime_s(&tm, &t);
#else
    gmtime_r(&t, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tm);
    return std::string(buf);
}

std::string baseNameLower(const std::string& url) {
    std::string u = url;
    while (!u.empty() && (u.back() == '/' || u.back() == ' ')) u.pop_back();
    const auto slash = u.find_last_of('/');
    if (slash != std::string::npos) u = u.substr(slash + 1);
    return toLower(u);
}

bool looksLikeUrl(const std::string& s) {
    return startsWith(s, "http://") || startsWith(s, "https://");
}

long long numericId(const std::string& s) {
    std::string digits;
    for (char c : s) {
        if (std::isdigit(static_cast<unsigned char>(c))) digits.push_back(c);
        else if (!digits.empty()) break;
    }
    if (digits.empty()) return 0;
    try {
        return std::stoll(digits);
    } catch (...) {
        return 0;
    }
}

// --- XBRL helpers ----------------------------------------------------------

struct XbrlContext {
    std::string start;
    std::string end;
    std::string instant;
    bool dimensional = false;
    std::vector<std::string> memberLabels;    ///< local member names, "Member" suffix stripped
    std::vector<std::string> dimensionNames;  ///< local dimension attribute names
};

std::string localTail(std::string qname) {
    const auto colon = qname.find(':');
    if (colon != std::string::npos) qname = qname.substr(colon + 1);
    return qname;
}

/// Local name of a (possibly namespace-prefixed) XML element name.
std::string xmlLocalName(const char* qname) {
    return localTail(qname ? qname : "");
}

pugi::xml_node childByLocalName(const pugi::xml_node& node, const std::string& local) {
    for (pugi::xml_node child : node.children()) {
        if (xmlLocalName(child.name()) == local) return child;
    }
    return pugi::xml_node();
}

std::string childLocalText(const pugi::xml_node& node, const std::string& local) {
    const pugi::xml_node child = childByLocalName(node, local);
    return child ? trim(child.text().get()) : std::string();
}

std::string memberLabel(std::string raw) {
    raw = trim(raw);
    const auto colon = raw.rfind(':');
    if (colon != std::string::npos) raw = raw.substr(colon + 1);
    const std::string suffix = "Member";
    if (raw.size() > suffix.size() && raw.compare(raw.size() - suffix.size(), suffix.size(), suffix) == 0) {
        raw.resize(raw.size() - suffix.size());
    }
    return raw;
}

void collectDimensions(const pugi::xml_node& node, XbrlContext& ctx) {
    for (pugi::xml_node child : node.children()) {
        const std::string name = xmlLocalName(child.name());
        if (name == "explicitMember") {
            ctx.dimensional = true;
            const std::string dim = localTail(child.attribute("dimension").value());
            if (!dim.empty()) ctx.dimensionNames.push_back(dim);
            ctx.memberLabels.push_back(memberLabel(child.text().get()));
        } else if (name == "typedMember") {
            ctx.dimensional = true;
            const std::string dim = localTail(child.attribute("dimension").value());
            if (!dim.empty()) ctx.dimensionNames.push_back(dim);
            ctx.memberLabels.push_back(std::string());
        } else {
            collectDimensions(child, ctx);
        }
    }
}

std::optional<XbrlContext> readContext(const pugi::xml_node& node) {
    XbrlContext ctx;
    const pugi::xml_node period = childByLocalName(node, "period");
    if (!period) return std::nullopt;
    const std::string start = childLocalText(period, "startDate");
    const std::string end = childLocalText(period, "endDate");
    const std::string inst = childLocalText(period, "instant");
    if (!start.empty()) ctx.start = normalizeDate(start).value_or(start);
    if (!end.empty()) ctx.end = normalizeDate(end).value_or(end);
    if (!inst.empty()) ctx.instant = normalizeDate(inst).value_or(inst);
    collectDimensions(node, ctx);
    return ctx;
}

bool parseXbrlDocument(const std::string& xml, pugi::xml_document& doc, std::string& error) {
    if (xml.empty()) {
        error = "empty XBRL document";
        return false;
    }
    const pugi::xml_parse_result result = doc.load_buffer(xml.data(), xml.size(), pugi::parse_default);
    if (!result) {
        error = std::string("XML parse error: ") + result.description();
        return false;
    }
    const pugi::xml_node root = doc.document_element();
    if (!root) {
        error = "XML document has no root element";
        return false;
    }
    if (xmlLocalName(root.name()) != "xbrl") {
        error = std::string("unexpected XML root element '") + root.name() + "' (expected xbrli:xbrl)";
        return false;
    }
    return true;
}

}  // namespace

// ---------------------------------------------------------------------------
// Quote
// ---------------------------------------------------------------------------

bool parseQuote(const std::string& body, DatasetMeta& meta, QuoteSnapshot& out) {
    json j;
    std::string perr;
    if (!parseJson(body, j, perr)) {
        fail(meta, perr);
        return false;
    }
    const json& arr = objField(j, "equityResponse");
    if (!arr.is_array() || arr.empty() || !arr[0].is_object()) {
        // NSE returns {"error":"Unexpected end of JSON input"} for invalid symbols.
        const std::string detail = jsonString(j, "error");
        fail(meta, detail.empty() ? "missing equityResponse in quote payload" : ("NSE error: " + detail));
        return false;
    }
    const json& r = arr[0];
    const json& metaData = objField(r, "metaData");
    const json& priceInfo = objField(r, "priceInfo");
    const json& tradeInfo = objField(r, "tradeInfo");
    const json& secInfo = objField(r, "secInfo");

    const DatasetMeta savedMeta = meta;
    out = QuoteSnapshot{};
    out.meta = savedMeta;
    meta = savedMeta;
    out.symbol = jsonString(metaData, "symbol");
    out.series = jsonString(metaData, "series");
    out.identifier = jsonString(metaData, "identifier");
    out.companyName = jsonString(metaData, "companyName");
    out.isin = jsonString(metaData, "isinCode");
    out.marketType = jsonString(metaData, "marketType");
    out.symbolStatus = jsonString(metaData, "symbolStatus");

    // During the session NSE may send metaData.lastPrice as null, closePrice as 0 and the
    // live price only in tradeInfo.lastPrice (or vice versa). Prefer a non-zero value in
    // source priority order; fall back to an explicitly reported zero only if that is all
    // the source provides.
    auto firstPrice = [](std::initializer_list<std::optional<double>> candidates) -> std::optional<double> {
        std::optional<double> zero;
        for (const auto& v : candidates) {
            if (!v) continue;
            if (*v != 0.0) return v;
            if (!zero) zero = v;
        }
        return zero;
    };
    out.lastPrice = firstPrice({jsonOptDouble(metaData, "lastPrice"), jsonOptDouble(tradeInfo, "lastPrice"),
                                jsonOptDouble(metaData, "closePrice")});
    out.previousClose = jsonOptDouble(metaData, "previousClose");
    out.open = jsonOptDouble(metaData, "open");
    out.dayHigh = jsonOptDouble(metaData, "dayHigh");
    out.dayLow = jsonOptDouble(metaData, "dayLow");
    out.averagePrice = jsonOptDouble(metaData, "averagePrice");
    out.vwap = jsonOptDouble(metaData, "finalCTSVWAP");
    out.change = jsonOptDouble(metaData, "change");
    out.pChange = jsonOptDouble(metaData, "pChange");
    out.basePrice = jsonOptDouble(metaData, "basePrice");

    out.yearHigh = jsonOptDouble(priceInfo, "yearHigh");
    out.yearLow = jsonOptDouble(priceInfo, "yearLow");
    out.yearHighDate = jsonString(priceInfo, "yearHightDt");  // source spelling
    out.yearLowDate = jsonString(priceInfo, "yearLowDt");
    out.tickSize = jsonOptDouble(priceInfo, "tickSize");
    out.priceBand = jsonString(priceInfo, "priceBand");
    out.dailyVolatility = jsonOptDouble(priceInfo, "cmDailyVolatility");
    out.annualVolatility = jsonOptDouble(priceInfo, "cmAnnualVolatility");
    if (!out.priceBand.empty()) {
        const auto dash = out.priceBand.find('-', 1);
        if (dash != std::string::npos) {
            out.lowerBand = parseNumber(out.priceBand.substr(0, dash));
            out.upperBand = parseNumber(out.priceBand.substr(dash + 1));
        }
    }

    out.issuedSize = jsonOptDouble(tradeInfo, "issuedSize");
    out.freeFloatMarketCap = jsonOptDouble(tradeInfo, "ffmc");
    out.totalMarketCap = jsonOptDouble(tradeInfo, "totalMarketCap");
    out.faceValue = jsonOptDouble(tradeInfo, "faceValue");
    out.totalTradedVolume = jsonOptDouble(tradeInfo, "totalTradedVolume");
    out.totalTradedValue = jsonOptDouble(tradeInfo, "totalTradedValue");
    out.deliveryQuantity = jsonOptDouble(tradeInfo, "deliveryquantity");
    out.deliveryPercent = jsonOptDouble(tradeInfo, "deliveryToTradedQuantity");
    out.applicableMargin = jsonOptDouble(tradeInfo, "applicableMargin");

    out.listingDate = jsonString(secInfo, "listingDate");
    out.basicIndustry = jsonString(secInfo, "basicIndustry");
    out.macroSector = jsonString(secInfo, "macro");
    out.sector = jsonString(secInfo, "sector");
    out.industryInfo = jsonString(secInfo, "industryInfo");
    out.indexMembership = trim(jsonString(secInfo, "index"));
    out.listingStatus = jsonString(secInfo, "secStatus");
    out.securityVar = jsonOptDouble(secInfo, "securityvar");
    if (!out.deliveryQuantity) out.deliveryQuantity = parseNumber(jsonString(secInfo, "deliveryQuantity"));

    out.lastUpdateTime = jsonString(r, "lastUpdateTime");
    if (out.lastUpdateTime.empty()) out.lastUpdateTime = jsonString(metaData, "lastUpdateTime");

    meta.recordCount = 1;
    meta.status = DataStatus::Success;
    meta.dataAsOf = out.lastUpdateTime;
    return true;
}

// ---------------------------------------------------------------------------
// Historical daily prices API
// ---------------------------------------------------------------------------

std::vector<DailyCandle> parseHistoricalApi(const std::string& body, DatasetMeta& meta) {
    std::vector<DailyCandle> candles;
    json j;
    std::string perr;
    if (!parseJson(body, j, perr)) {
        fail(meta, perr);
        return candles;
    }
    if (!j.is_object()) {
        fail(meta, "historical price payload is not a JSON object");
        return candles;
    }
    auto it = j.find("data");
    if (it == j.end() || it->is_null()) {
        fail(meta, "historical price payload has no 'data' field");
        return candles;
    }
    if (!it->is_array()) {
        fail(meta, "historical price 'data' is not an array");
        return candles;
    }
    std::size_t skipped = 0;
    std::map<std::string, DailyCandle> byKey;
    for (const json& row : *it) {
        if (!row.is_object()) {
            ++skipped;
            continue;
        }
        std::string ts = jsonString(row, "mTIMESTAMP");
        if (ts.empty()) ts = jsonString(row, "CH_TIMESTAMP");
        auto date = normalizeDate(ts);
        if (!date) {
            ++skipped;
            continue;
        }
        DailyCandle c;
        c.date = *date;
        c.series = jsonString(row, "CH_SERIES");
        c.previousClose = jsonOptDouble(row, "CH_PREVIOUS_CLS_PRICE");
        c.open = jsonOptDouble(row, "CH_OPENING_PRICE");
        c.high = jsonOptDouble(row, "CH_TRADE_HIGH_PRICE");
        c.low = jsonOptDouble(row, "CH_TRADE_LOW_PRICE");
        c.lastPrice = jsonOptDouble(row, "CH_LAST_TRADED_PRICE");
        c.close = jsonOptDouble(row, "CH_CLOSING_PRICE");
        c.vwap = jsonOptDouble(row, "VWAP");
        c.tradedQuantity = jsonOptDouble(row, "CH_TOT_TRADED_QTY");
        c.tradedValue = jsonOptDouble(row, "CH_TOT_TRADED_VAL");
        c.trades = jsonOptDouble(row, "CH_TOTAL_TRADES");
        c.deliveryQuantity = jsonOptDouble(row, "COP_DELIV_QTY");
        c.deliveryPercent = jsonOptDouble(row, "COP_DELIV_PERC");
        c.source = "nse.historicalOR";
        byKey[c.date + "|" + c.series] = c;  // identical dates are deduplicated, last wins
    }
    for (auto& kv : byKey) candles.push_back(kv.second);
    std::sort(candles.begin(), candles.end(), [](const DailyCandle& a, const DailyCandle& b) {
        if (a.date != b.date) return a.date < b.date;
        return a.series < b.series;
    });
    meta.recordCount = candles.size();
    const std::size_t totalRows = it->size();
    if (skipped > 0 && candles.empty()) {
        fail(meta, "all " + std::to_string(skipped) + " historical rows lacked a valid date");
        return candles;
    }
    if (skipped > 0) {
        meta.status = DataStatus::Partial;
        meta.notes = std::to_string(skipped) + " of " + std::to_string(totalRows) + " rows skipped (invalid date)";
        if (!candles.empty()) meta.dataAsOf = candles.back().date;
        return candles;
    }
    if (candles.empty()) {
        meta.status = DataStatus::Empty;
        meta.notes = "no rows returned for the requested window";
        return candles;
    }
    meta.status = DataStatus::Success;
    meta.dataAsOf = candles.back().date;
    return candles;
}

// ---------------------------------------------------------------------------
// Bhavcopy archive CSV
// ---------------------------------------------------------------------------

BhavcopyParseResult parseBhavcopyCsv(const std::string& csvText, bool udiff, const std::string& symbol,
                                     const std::string& fallbackIsoDate) {
    BhavcopyParseResult result;
    const auto table = parseCsv(csvText);
    if (table.empty()) {
        result.error = "empty CSV";
        return result;
    }
    std::map<std::string, int> cols;
    for (std::size_t i = 0; i < table[0].size(); ++i) cols[toLower(trim(table[0][i]))] = static_cast<int>(i);
    auto col = [&](const char* name) -> int {
        auto it = cols.find(toLower(name));
        return it == cols.end() ? -1 : it->second;
    };
    auto cell = [](const std::vector<std::string>& row, int idx) -> const std::string& {
        static const std::string kEmpty;
        if (idx < 0 || static_cast<std::size_t>(idx) >= row.size()) return kEmpty;
        return row[static_cast<std::size_t>(idx)];
    };
    auto num = [&](const std::vector<std::string>& row, int idx) -> std::optional<double> {
        if (idx < 0) return std::nullopt;
        return parseNumber(cell(row, idx));
    };

    const int cSym = col(udiff ? "TckrSymb" : "SYMBOL");
    const int cSeries = col(udiff ? "SctySrs" : "SERIES");
    const int cOpen = col(udiff ? "OpnPric" : "OPEN");
    const int cHigh = col(udiff ? "HghPric" : "HIGH");
    const int cLow = col(udiff ? "LwPric" : "LOW");
    const int cClose = col(udiff ? "ClsPric" : "CLOSE");
    const int cLast = col(udiff ? "LastPric" : "LAST");
    const int cPrev = col(udiff ? "PrvsClsgPric" : "PREVCLOSE");
    const int cQty = col(udiff ? "TtlTradgVol" : "TOTTRDQTY");
    const int cVal = col(udiff ? "TtlTrfVal" : "TOTTRDVAL");
    const int cTrades = col(udiff ? "TtlNbOfTxsExctd" : "TOTALTRADES");
    const int cDate = col(udiff ? "TradDt" : "TIMESTAMP");
    const int cSgmt = udiff ? col("Sgmt") : -1;
    const int cType = udiff ? col("FinInstrmTp") : -1;
    const int cDelivQty = col(udiff ? "DelivQty" : "DELIV_QTY");
    const int cDelivPct = col(udiff ? "DelivPer" : "DELIV_PER");
    if (cSym < 0 || cSeries < 0 || cClose < 0) {
        result.error = "bhavcopy header missing required columns";
        return result;
    }
    result.headerOk = true;
    const std::string wanted = toUpper(trim(symbol));
    for (std::size_t r = 1; r < table.size(); ++r) {
        const auto& row = table[r];
        if (static_cast<std::size_t>(cSym) >= row.size()) continue;
        if (toUpper(trim(cell(row, cSym))) != wanted) continue;
        if (udiff) {
            if (cSgmt >= 0 && !cell(row, cSgmt).empty() && toUpper(cell(row, cSgmt)) != "CM") continue;
            if (cType >= 0 && !cell(row, cType).empty() && toUpper(cell(row, cType)) != "STK") continue;
        }
        std::string dateIso = isoDateOrRaw(cell(row, cDate));
        if (!isIsoDate(dateIso)) dateIso = fallbackIsoDate;
        DailyCandle c;
        c.date = dateIso;
        c.series = cell(row, cSeries);
        c.previousClose = num(row, cPrev);
        c.open = num(row, cOpen);
        c.high = num(row, cHigh);
        c.low = num(row, cLow);
        c.lastPrice = num(row, cLast);
        c.close = num(row, cClose);
        c.tradedQuantity = num(row, cQty);
        c.tradedValue = num(row, cVal);
        c.trades = num(row, cTrades);
        c.deliveryQuantity = num(row, cDelivQty);
        c.deliveryPercent = num(row, cDelivPct);
        c.source = udiff ? "nse.archive.udiff" : "nse.archive.legacy";
        result.rows.push_back(std::move(c));
    }
    return result;
}

// ---------------------------------------------------------------------------
// Intraday
// ---------------------------------------------------------------------------

bool parseIntraday(const std::string& body, DatasetMeta& meta, IntradaySeries& out) {
    json j;
    std::string perr;
    if (!parseJson(body, j, perr)) {
        fail(meta, perr);
        return false;
    }
    if (!j.is_object()) {
        fail(meta, "intraday payload is not a JSON object");
        return false;
    }
    const json& pts = objField(j, "grapthData");
    if (!pts.is_array()) {
        fail(meta, "intraday payload has no 'grapthData' array");
        return false;
    }
    const DatasetMeta savedMeta = meta;
    out = IntradaySeries{};
    out.meta = savedMeta;
    meta = savedMeta;
    out.identifier = jsonString(j, "identifier");
    out.name = jsonString(j, "name");
    out.closePrice = jsonOptDouble(j, "closePrice");
    std::size_t skipped = 0;
    std::map<long long, IntradayPoint> byTime;
    for (const json& p : pts) {
        if (!p.is_array() || p.size() < 2) {
            ++skipped;
            continue;
        }
        auto ms = jsonNumber(p[0]);
        auto price = jsonNumber(p[1]);
        if (!ms || !price) {
            ++skipped;
            continue;
        }
        IntradayPoint point;
        point.epochMs = static_cast<std::int64_t>(std::llround(*ms));
        point.price = *price;
        point.timestampUtc = isoFromEpochMs(point.epochMs);
        if (p.size() >= 3 && p[2].is_string()) point.rawTime = p[2].get<std::string>();
        byTime[point.epochMs] = point;
    }
    for (auto& kv : byTime) out.points.push_back(kv.second);
    meta.recordCount = out.points.size();
    if (skipped > 0 && out.points.empty()) {
        fail(meta, "all intraday points were malformed");
        return false;
    }
    if (skipped > 0) {
        meta.status = DataStatus::Partial;
        meta.notes = std::to_string(skipped) + " malformed intraday points skipped";
    } else {
        meta.status = out.points.empty() ? DataStatus::Empty : DataStatus::Success;
    }
    if (!out.points.empty()) meta.dataAsOf = out.points.back().timestampUtc;
    return true;
}

// ---------------------------------------------------------------------------
// Announcements
// ---------------------------------------------------------------------------

bool parseAnnouncements(const std::string& body, DatasetMeta& meta, std::vector<Announcement>& out) {
    out.clear();
    json j;
    std::string perr;
    if (!parseJson(body, j, perr)) {
        fail(meta, perr);
        return false;
    }
    std::vector<json> rows;
    std::string aerr;
    if (!extractArray(j, rows, aerr)) {
        fail(meta, aerr);
        return false;
    }
    std::set<std::string> seen;
    std::size_t duplicates = 0;
    for (const json& r : rows) {
        if (!r.is_object()) continue;
        Announcement a;
        a.seqId = jsonString(r, "seq_id");
        if (a.seqId.empty()) a.seqId = jsonString(r, "seqId");
        if (!a.seqId.empty() && !seen.insert(a.seqId).second) {
            ++duplicates;
            continue;
        }
        a.symbol = jsonString(r, "symbol");
        a.companyName = jsonString(r, "sm_name");
        if (a.companyName.empty()) a.companyName = jsonString(r, "companyName");
        a.isin = jsonString(r, "sm_isin");
        a.category = jsonString(r, "desc");
        a.description = jsonString(r, "attchmntText");
        a.headline = a.description.empty() ? a.category : a.description;
        a.attachmentUrl = jsonString(r, "attchmntFile");
        a.attachmentSize = jsonString(r, "attFileSize");
        if (a.attachmentSize.empty()) a.attachmentSize = jsonString(r, "fileSize");
        a.broadcastAt = jsonString(r, "an_dt");
        a.disseminatedAt = jsonString(r, "exchdisstime");
        a.timestampRaw = jsonString(r, "dt");
        a.industry = jsonString(r, "smIndustry");
        if (r.contains("hasXbrl") && !r["hasXbrl"].is_null()) {
            a.hasXbrl = jsonOptBool(r, "hasXbrl", false);
        }
        out.push_back(std::move(a));
    }
    if (duplicates > 0) meta.notes = std::to_string(duplicates) + " duplicate seq_id rows removed";
    if (!out.empty()) meta.dataAsOf = out.front().broadcastAt;
    finish(meta, out.size());
    return true;
}

// ---------------------------------------------------------------------------
// Corporate actions
// ---------------------------------------------------------------------------

bool parseCorporateActions(const std::string& body, DatasetMeta& meta, std::vector<CorporateAction>& out) {
    out.clear();
    json j;
    std::string perr;
    if (!parseJson(body, j, perr)) {
        fail(meta, perr);
        return false;
    }
    std::vector<json> rows;
    std::string aerr;
    if (!extractArray(j, rows, aerr)) {
        fail(meta, aerr);
        return false;
    }
    for (const json& r : rows) {
        if (!r.is_object()) continue;
        CorporateAction a;
        a.symbol = jsonString(r, "symbol");
        a.companyName = jsonString(r, "comp");
        a.series = jsonString(r, "series");
        a.isin = jsonString(r, "isin");
        a.subject = jsonString(r, "subject");
        a.exDate = isoDateOrRaw(jsonString(r, "exDate"));
        a.recordDate = isoDateOrRaw(jsonString(r, "recDate"));
        a.bookClosureStart = isoDateOrRaw(jsonString(r, "bcStartDate"));
        a.bookClosureEnd = isoDateOrRaw(jsonString(r, "bcEndDate"));
        a.ndStartDate = isoDateOrRaw(jsonString(r, "ndStartDate"));
        a.ndEndDate = isoDateOrRaw(jsonString(r, "ndEndDate"));
        a.faceValue = jsonString(r, "faceVal");
        a.broadcastAt = jsonString(r, "caBroadcastDate");
        out.push_back(std::move(a));
    }
    finish(meta, out.size());
    return true;
}

// ---------------------------------------------------------------------------
// Board meetings / event calendar / annual reports
// ---------------------------------------------------------------------------

bool parseBoardMeetings(const std::string& body, DatasetMeta& meta, std::vector<BoardMeeting>& out) {
    out.clear();
    json j;
    std::string perr;
    if (!parseJson(body, j, perr)) {
        fail(meta, perr);
        return false;
    }
    std::vector<json> rows;
    std::string aerr;
    if (!extractArray(j, rows, aerr)) {
        fail(meta, aerr);
        return false;
    }
    for (const json& r : rows) {
        if (!r.is_object()) continue;
        BoardMeeting m;
        m.symbol = jsonString(r, "bm_symbol");
        if (m.symbol.empty()) m.symbol = jsonString(r, "symbol");
        m.companyName = jsonString(r, "sm_name");
        m.isin = jsonString(r, "sm_isin");
        m.meetingDate = isoDateOrRaw(jsonString(r, "bm_date"));
        m.purpose = jsonString(r, "bm_purpose");
        m.description = jsonString(r, "bm_desc");
        m.broadcastAt = jsonString(r, "bm_timestamp");
        m.attachmentUrl = jsonString(r, "attachment");
        m.meetingType = jsonString(r, "meetingType");
        m.originalMeetingDate = isoDateOrRaw(jsonString(r, "oriiginalMeetingDate"));  // source spelling
        m.proposedMeetingDate = isoDateOrRaw(jsonString(r, "proposedMeetingDate"));
        out.push_back(std::move(m));
    }
    finish(meta, out.size());
    return true;
}

bool parseEventCalendar(const std::string& body, DatasetMeta& meta, std::vector<EventCalendarEntry>& out) {
    out.clear();
    json j;
    std::string perr;
    if (!parseJson(body, j, perr)) {
        fail(meta, perr);
        return false;
    }
    std::vector<json> rows;
    std::string aerr;
    if (!extractArray(j, rows, aerr)) {
        fail(meta, aerr);
        return false;
    }
    for (const json& r : rows) {
        if (!r.is_object()) continue;
        EventCalendarEntry e;
        e.symbol = jsonString(r, "symbol");
        e.company = jsonString(r, "company");
        e.purpose = jsonString(r, "purpose");
        e.description = jsonString(r, "bm_desc");
        e.date = isoDateOrRaw(jsonString(r, "date"));
        out.push_back(std::move(e));
    }
    finish(meta, out.size());
    return true;
}

bool parseAnnualReports(const std::string& body, DatasetMeta& meta, std::vector<AnnualReport>& out) {
    out.clear();
    json j;
    std::string perr;
    if (!parseJson(body, j, perr)) {
        fail(meta, perr);
        return false;
    }
    std::vector<json> rows;
    std::string aerr;
    if (!extractArray(j, rows, aerr)) {
        fail(meta, aerr);
        return false;
    }
    for (const json& r : rows) {
        if (!r.is_object()) continue;
        AnnualReport a;
        a.companyName = jsonString(r, "companyName");
        a.fromYear = jsonString(r, "fromYr");
        a.toYear = jsonString(r, "toYr");
        a.submissionType = jsonString(r, "submission_type");
        a.broadcastAt = jsonString(r, "broadcast_dttm");
        a.disseminatedAt = jsonString(r, "disseminationDateTime");
        a.fileName = jsonString(r, "fileName");
        a.attachmentSize = jsonString(r, "attFileSize");
        out.push_back(std::move(a));
    }
    finish(meta, out.size());
    return true;
}

// ---------------------------------------------------------------------------
// Credit ratings / insider trades / pledges
// ---------------------------------------------------------------------------

bool parseCreditRatings(const std::string& body, DatasetMeta& meta, std::vector<CreditRating>& out) {
    out.clear();
    json j;
    std::string perr;
    if (!parseJson(body, j, perr)) {
        fail(meta, perr);
        return false;
    }
    std::vector<json> rows;
    std::string aerr;
    if (!extractArray(j, rows, aerr)) {
        fail(meta, aerr);
        return false;
    }
    for (const json& r : rows) {
        if (!r.is_object()) continue;
        CreditRating c;
        c.appId = jsonString(r, "AppID");
        c.symbol = jsonString(r, "Symbol");
        c.companyName = jsonString(r, "CompanyName");
        c.isin = jsonString(r, "ISIN");
        c.subject = jsonString(r, "Subject");
        c.agency = jsonString(r, "NameOfCRAgency");
        c.rating = jsonString(r, "CreditRating");
        c.ratingAction = jsonString(r, "RatingAction");
        c.outlook = jsonString(r, "Outlook");
        c.ratingDateRaw = jsonString(r, "DateofCR");
        c.reportingDate = jsonString(r, "ReportingDate");
        c.broadcastAt = jsonString(r, "BroadcastDateTime");
        c.earlierAvailable = jsonRaw(r, "EarlierCRAvailable");
        c.earlierAgency = jsonString(r, "NameOfCRAgencyEarlier");
        c.earlierRating = jsonString(r, "CreditRatingEarlier");
        c.earlierRatingAction = jsonString(r, "RatingActionEarlier");
        c.earlierOutlook = jsonString(r, "OutlookEarlier");
        out.push_back(std::move(c));
    }
    finish(meta, out.size());
    return true;
}

bool parseInsiderTrades(const std::string& body, DatasetMeta& meta, std::vector<InsiderTrade>& out) {
    out.clear();
    json j;
    std::string perr;
    if (!parseJson(body, j, perr)) {
        fail(meta, perr);
        return false;
    }
    if (!j.is_object() || !objField(j, "data").is_array()) {
        fail(meta, "insider trading payload has no 'data' array");
        return false;
    }
    for (const json& r : objField(j, "data")) {
        if (!r.is_object()) continue;
        InsiderTrade t;
        t.did = jsonString(r, "did");
        t.pid = jsonString(r, "pid");
        t.symbol = jsonString(r, "symbol");
        t.company = jsonString(r, "company");
        t.acquirerName = jsonString(r, "acqName");
        t.personCategory = jsonString(r, "personCategory");
        t.acquisitionMode = jsonString(r, "acqMode");
        t.transactionType = jsonString(r, "tdpTransactionType");
        t.securityType = jsonString(r, "secType");
        t.buyQuantity = jsonOptDouble(r, "buyQuantity");
        t.buyValue = jsonOptDouble(r, "buyValue");
        t.sellQuantity = jsonOptDouble(r, "sellquantity");
        t.sellValue = jsonOptDouble(r, "sellValue");
        t.securitiesAcquired = jsonOptDouble(r, "secAcq");
        t.beforeShares = jsonOptDouble(r, "befAcqSharesNo");
        t.beforePercent = jsonOptDouble(r, "befAcqSharesPer");
        t.afterShares = jsonOptDouble(r, "afterAcqSharesNo");
        t.afterPercent = jsonOptDouble(r, "afterAcqSharesPer");
        t.fromDate = isoDateOrRaw(jsonString(r, "acqfromDt"));
        t.toDate = isoDateOrRaw(jsonString(r, "acqtoDt"));
        t.intimationDate = isoDateOrRaw(jsonString(r, "intimDt"));
        t.date = jsonString(r, "date");
        t.xbrlUrl = jsonString(r, "xbrl");
        out.push_back(std::move(t));
    }
    finish(meta, out.size());
    return true;
}

bool parsePledges(const std::string& body, DatasetMeta& meta, std::vector<PledgeRecord>& out) {
    out.clear();
    json j;
    std::string perr;
    if (!parseJson(body, j, perr)) {
        fail(meta, perr);
        return false;
    }
    if (!j.is_object() || !objField(j, "data").is_array()) {
        fail(meta, "pledged data payload has no 'data' array");
        return false;
    }
    for (const json& r : objField(j, "data")) {
        if (!r.is_object()) continue;
        PledgeRecord p;
        p.companyName = jsonString(r, "comName");
        p.periodEnd = jsonString(r, "shp");
        p.broadcastAt = jsonString(r, "broadcastDt");
        p.promoterHoldingPercent = jsonOptDouble(r, "percPromoterHolding");
        p.promoterSharesPledgedPercent = jsonOptDouble(r, "percSharesPledged");
        p.sharesPledged = jsonOptDouble(r, "noOfPledgeShare");
        p.promoterHoldingShares = jsonOptDouble(r, "totPromoterHolding");
        p.publicHoldingShares = jsonOptDouble(r, "totPublicHolding");
        p.totalIssuedShares = jsonOptDouble(r, "totIssuedShares");
        p.totalDematShares = jsonOptDouble(r, "totDematShares");
        p.nbfcPromoterShares = jsonOptDouble(r, "nbfcPromoShare");
        p.nbfcNonPromoterShares = jsonOptDouble(r, "nbfcNonPromoShare");
        out.push_back(std::move(p));
    }
    finish(meta, out.size());
    return true;
}

// ---------------------------------------------------------------------------
// Financial results listings
// ---------------------------------------------------------------------------

bool parseIntegratedFilingsPage(const std::string& body, int requestedPage, DatasetMeta& meta,
                                std::vector<FinancialStatement>& out, int& totalCount, int& responsePage,
                                int& pageSize) {
    totalCount = 0;
    responsePage = -1;
    pageSize = 0;
    json j;
    std::string perr;
    if (!parseJson(body, j, perr)) {
        fail(meta, perr);
        return false;
    }
    if (!j.is_object() || !objField(j, "data").is_array()) {
        fail(meta, "integrated filings payload has no 'data' array");
        return false;
    }
    totalCount = static_cast<int>(jsonOptInt(j, "totalCount").value_or(0));
    responsePage = static_cast<int>(jsonOptInt(j, "page").value_or(requestedPage - 1));
    pageSize = static_cast<int>(jsonOptInt(j, "size").value_or(0));
    std::size_t skipped = 0;
    for (const json& r : objField(j, "data")) {
        if (!r.is_object()) {
            ++skipped;
            continue;
        }
        FinancialStatement s;
        s.sourceKind = "integrated";
        s.seqId = jsonString(r, "seq_Id");
        s.symbol = jsonString(r, "symbol");
        s.companyName = jsonString(r, "cmName");
        if (s.companyName.empty()) s.companyName = jsonString(r, "smName");
        const std::string qe = jsonString(r, "qe_Date");
        auto qeIso = normalizeDate(qe);
        if (!qeIso) {
            ++skipped;
            continue;
        }
        s.periodEnd = *qeIso;
        s.basis = normalizeBasis(jsonString(r, "consolidated"));
        s.audited = jsonString(r, "audited");
        const std::string sub = jsonString(r, "type_Sub", "Original");
        s.filingNature = toLower(sub).find("revis") != std::string::npos ? "Revised" : sub;
        s.resultType = jsonString(r, "type", "Integrated Filing- Financials");
        s.broadcastAt = jsonString(r, "broadcast_Date");
        s.filedAt = jsonString(r, "creation_Date");
        s.revisedAt = jsonString(r, "revised_Date");
        s.revisedRemark = jsonString(r, "revision_Remark");
        const std::string xbrl = jsonString(r, "xbrl");
        if (looksLikeUrl(xbrl) && !startsWith(baseNameLower(xbrl), "-")) {
            s.xbrlUrl = xbrl;
            s.xbrlAvailable = true;
        }
        const std::string ixbrl = jsonString(r, "ixbrl");
        if (looksLikeUrl(ixbrl)) s.ixbrlUrl = ixbrl;
        const std::string pdf = jsonString(r, "pdf_attach");
        if (looksLikeUrl(pdf)) s.pdfUrl = pdf;
        s.attachmentSize = jsonString(r, "attFileSize");
        out.push_back(std::move(s));
    }
    meta.recordCount = static_cast<std::size_t>(std::max(0, totalCount)) > 0
                           ? static_cast<std::size_t>(totalCount)
                           : objField(j, "data").size();
    if (skipped > 0) {
        meta.notes = std::to_string(skipped) + " integrated rows without a parseable qe_Date skipped";
    }
    meta.status = objField(j, "data").empty() ? DataStatus::Empty : DataStatus::Success;
    if (skipped > 0 && !objField(j, "data").empty()) meta.status = DataStatus::Partial;
    return true;
}

bool parseLegacyResults(const std::string& body, const std::string& period, DatasetMeta& meta,
                        std::vector<FinancialStatement>& out) {
    json j;
    std::string perr;
    if (!parseJson(body, j, perr)) {
        fail(meta, perr);
        return false;
    }
    std::vector<json> rows;
    std::string aerr;
    if (!extractArray(j, rows, aerr)) {
        fail(meta, aerr);
        return false;
    }
    std::size_t skipped = 0;
    for (const json& r : rows) {
        if (!r.is_object()) {
            ++skipped;
            continue;
        }
        auto endIso = optIso(r, "toDate");
        if (!endIso) {
            ++skipped;
            continue;
        }
        FinancialStatement s;
        s.sourceKind = "legacy";
        s.seqId = jsonString(r, "seqNumber");
        s.symbol = jsonString(r, "symbol");
        s.companyName = jsonString(r, "companyName");
        s.isin = jsonString(r, "isin");
        s.basis = normalizeBasis(jsonString(r, "consolidated"));
        s.audited = jsonString(r, "audited");
        s.filingNature = jsonString(r, "type_Sub", "Original");
        s.resultType = jsonString(r, "period", period);
        s.relatingTo = jsonString(r, "relatingTo");
        s.periodEnd = *endIso;
        s.periodStart = optIso(r, "fromDate").value_or("");
        s.cumulative = toLower(jsonString(r, "cumulative")) == "cumulative";
        s.broadcastAt = jsonString(r, "broadCastDate");
        s.filedAt = jsonString(r, "filingDate");
        const std::string xbrl = jsonString(r, "xbrl");
        if (looksLikeUrl(xbrl) && !startsWith(baseNameLower(xbrl), "-")) {
            s.xbrlUrl = xbrl;
            s.xbrlAvailable = true;
        }
        const std::string detailed = jsonString(r, "resultDetailedDataLink");
        if (looksLikeUrl(detailed)) s.pdfUrl = detailed;
        out.push_back(std::move(s));
    }
    meta.status = out.empty() ? DataStatus::Empty : (skipped > 0 ? DataStatus::Partial : DataStatus::Success);
    meta.recordCount = out.size();
    if (skipped > 0) meta.notes = std::to_string(skipped) + " legacy rows without a parseable toDate skipped";
    return true;
}

namespace {

std::string filingKey(const FinancialStatement& s) {
    if (!s.xbrlUrl.empty()) return "url:" + baseNameLower(s.xbrlUrl);
    return "meta:" + s.periodEnd + "|" + s.basis + "|" + s.filingNature + "|" + s.relatingTo;
}

bool isRevisedNature(const FinancialStatement& s) {
    return toLower(s.filingNature).find("revis") != std::string::npos;
}

}  // namespace

void mergeAndDedupeFilings(FinancialData& data) {
    std::vector<FinancialStatement> merged;
    std::map<std::string, std::size_t> index;
    for (auto& row : data.filings) {
        const std::string key = filingKey(row);
        auto it = index.find(key);
        if (it == index.end()) {
            index[key] = merged.size();
            merged.push_back(row);
            continue;
        }
        FinancialStatement& dst = merged[it->second];
        if (dst.sourceKind == "legacy" && row.sourceKind == "integrated") {
            // Integrated filings carry newer metadata (iXBRL, PDF, revision flags).
            FinancialStatement combined = row;
            if (combined.isin.empty()) combined.isin = dst.isin;
            if (combined.companyName.empty()) combined.companyName = dst.companyName;
            if (combined.relatingTo.empty()) combined.relatingTo = dst.relatingTo;
            if (combined.periodStart.empty()) combined.periodStart = dst.periodStart;
            if (combined.broadcastAt.empty()) combined.broadcastAt = dst.broadcastAt;
            if (combined.filedAt.empty()) combined.filedAt = dst.filedAt;
            dst = combined;
        } else {
            if (dst.isin.empty()) dst.isin = row.isin;
            if (dst.companyName.empty()) dst.companyName = row.companyName;
            if (dst.xbrlUrl.empty() && !row.xbrlUrl.empty()) {
                dst.xbrlUrl = row.xbrlUrl;
                dst.xbrlAvailable = row.xbrlAvailable;
            }
            if (dst.pdfUrl.empty() && !row.pdfUrl.empty()) dst.pdfUrl = row.pdfUrl;
            if (dst.periodStart.empty() && !row.periodStart.empty()) dst.periodStart = row.periodStart;
            if (dst.broadcastAt.empty() && !row.broadcastAt.empty()) dst.broadcastAt = row.broadcastAt;
            if (dst.filedAt.empty() && !row.filedAt.empty()) dst.filedAt = row.filedAt;
            if (dst.revisedAt.empty() && !row.revisedAt.empty()) dst.revisedAt = row.revisedAt;
            if (dst.revisedRemark.empty() && !row.revisedRemark.empty()) dst.revisedRemark = row.revisedRemark;
        }
    }

    // Group by logical quarter: (periodEnd, basis). Standalone and consolidated stay separate.
    std::map<std::string, std::vector<std::size_t>> groups;
    for (std::size_t i = 0; i < merged.size(); ++i) {
        groups[merged[i].periodEnd + "|" + merged[i].basis].push_back(i);
    }
    for (auto& kv : groups) {
        auto& idxs = kv.second;
        auto rank = [&](std::size_t i) {
            const auto& s = merged[i];
            const std::string stamp = !s.revisedAt.empty() ? s.revisedAt : s.broadcastAt;
            return std::make_tuple(isRevisedNature(s) ? 1 : 0, numericId(s.seqId), stamp);
        };
        std::size_t best = idxs.front();
        for (std::size_t i : idxs) {
            if (rank(i) > rank(best)) best = i;
        }
        for (std::size_t i : idxs) {
            if (i == best) {
                merged[i].canonicalForPeriod = true;
                merged[i].supersededBy.clear();
            } else {
                merged[i].canonicalForPeriod = false;
                merged[best].canonicalForPeriod = true;
                merged[i].supersededBy = merged[best].seqId.empty() ? std::to_string(best) : merged[best].seqId;
            }
        }
    }
    std::sort(merged.begin(), merged.end(), [](const FinancialStatement& a, const FinancialStatement& b) {
        if (a.periodEnd != b.periodEnd) return a.periodEnd > b.periodEnd;
        if (a.basis != b.basis) return a.basis < b.basis;  // Consolidated before Standalone
        if (a.filingNature != b.filingNature) return a.filingNature < b.filingNature;  // Original before Revised
        if (a.broadcastAt != b.broadcastAt) return a.broadcastAt > b.broadcastAt;
        return numericId(a.seqId) > numericId(b.seqId);
    });
    data.filings = std::move(merged);
    data.canonicalPeriodCount = groups.size();
}

std::vector<const FinancialStatement*> canonicalFilings(const FinancialData& data) {
    std::vector<const FinancialStatement*> result;
    for (const auto& f : data.filings) {
        if (f.canonicalForPeriod) result.push_back(&f);
    }
    std::sort(result.begin(), result.end(), [](const FinancialStatement* a, const FinancialStatement* b) {
        if (a->periodEnd != b->periodEnd) return a->periodEnd > b->periodEnd;
        return a->basis < b->basis;
    });
    return result;
}

// ---------------------------------------------------------------------------
// XBRL instance
// ---------------------------------------------------------------------------

bool parseXbrlInstance(const std::string& xml, DatasetMeta& meta, FinancialStatement& stmt) {
    stmt.xbrlParsed = false;
    stmt.facts.clear();
    stmt.parseNote.clear();
    pugi::xml_document doc;
    std::string error;
    if (!parseXbrlDocument(xml, doc, error)) {
        fail(meta, error);
        return false;
    }
    const pugi::xml_node root = doc.document_element();
    std::unordered_map<std::string, XbrlContext> contexts;
    std::vector<XbrlFact> facts;
    for (pugi::xml_node child : root.children()) {
        const std::string name = localTail(child.name());
        if (name == "context") {
            auto ctx = readContext(child);
            if (ctx) contexts[child.attribute("id").value()] = std::move(*ctx);
        } else if (name == "unit" || name == "schemaRef" || name == "roleRef" || name == "arcroleRef" ||
                   name == "linkbaseRef") {
            continue;
        } else {
            const pugi::xml_attribute ctxAttr = child.attribute("contextRef");
            if (!ctxAttr) continue;
            XbrlFact f;
            f.conceptName = name;
            f.contextRef = ctxAttr.value();
            f.unit = child.attribute("unitRef").value();
            f.decimals = child.attribute("decimals").value();
            f.valueRaw = trim(child.text().get());
            f.value = parseNumber(f.valueRaw);
            auto cit = contexts.find(f.contextRef);
            if (cit != contexts.end()) {
                const XbrlContext& c = cit->second;
                f.periodStart = c.start;
                f.periodEnd = c.end;
                f.instant = c.instant;
                f.dimensional = c.dimensional;
                f.dimensions = c.memberLabels;
            }
            facts.push_back(std::move(f));
        }
    }

    // Headline period: latest period end among dimension-free duration facts; shortest duration
    // ending at that date is the reporting period (quarter, or full year when quarter == year).
    std::string maxEnd;
    for (const auto& f : facts) {
        if (f.dimensional || f.periodStart.empty() || f.periodEnd.empty()) continue;
        if (!isIsoDate(f.periodStart) || !isIsoDate(f.periodEnd)) continue;
        if (maxEnd.empty() || f.periodEnd > maxEnd) maxEnd = f.periodEnd;
    }
    std::string headlineStart;
    std::string longestStart;
    if (!maxEnd.empty()) {
        for (const auto& f : facts) {
            if (f.dimensional || f.instant.size() || f.periodEnd != maxEnd) continue;
            if (!isIsoDate(f.periodStart)) continue;
            if (headlineStart.empty() || f.periodStart > headlineStart) headlineStart = f.periodStart;
            if (longestStart.empty() || f.periodStart < longestStart) longestStart = f.periodStart;
        }
    }
    const std::string primaryInstant = maxEnd;
    for (auto& f : facts) {
        if (f.dimensional) continue;
        if (!f.instant.empty()) {
            f.primaryPeriod = (f.instant == primaryInstant);
        } else if (!maxEnd.empty() && f.periodEnd == maxEnd && f.periodStart == headlineStart) {
            f.primaryPeriod = true;
        }
    }
    stmt.facts = std::move(facts);
    stmt.xbrlParsed = true;

    if (maxEnd.empty() || headlineStart.empty()) {
        stmt.parseNote = "no dimension-free duration contexts found";
        meta.recordCount = stmt.facts.size();
        meta.status = DataStatus::Success;
        return true;
    }

    // Old-format XBRL instances sometimes report the current quarter and the year-to-date /
    // full-year figures under distinct contexts that carry identical dates (e.g. "OneD"/"FourD").
    // For annual listings the cumulative figure (which the taxonomy emits after the current-period
    // one) is the meaningful headline; for quarterly listings the current-period figure comes first.
    const bool annualFiling = toLower(stmt.resultType).find("annual") != std::string::npos ||
                              toLower(stmt.relatingTo).find("annual") != std::string::npos ||
                              toLower(stmt.resultType).find("year") != std::string::npos;
    bool usedCumulativeDuplicate = false;
    auto durationValue = [&](std::initializer_list<const char*> concepts) -> std::optional<double> {
        for (const char* wanted : concepts) {
            const XbrlFact* picked = nullptr;
            for (const auto& f : stmt.facts) {
                if (!(f.primaryPeriod && f.instant.empty() && f.conceptName == wanted && f.value)) continue;
                if (!picked) {
                    picked = &f;
                } else if (annualFiling) {
                    picked = &f;  // later fact = full-period figure in duplicate-context forms
                    usedCumulativeDuplicate = true;
                } else {
                    break;
                }
            }
            if (picked && picked->value) return picked->value;
        }
        return std::nullopt;
    };
    auto instantValue = [&](std::initializer_list<const char*> concepts) -> std::optional<double> {
        for (const char* wanted : concepts) {
            for (const auto& f : stmt.facts) {
                if (f.primaryPeriod && !f.instant.empty() && f.conceptName == wanted && f.value) return f.value;
            }
        }
        return std::nullopt;
    };

    stmt.xbrlPeriodStart = headlineStart;
    stmt.xbrlPeriodEnd = maxEnd;
    if (stmt.periodStart.empty() || stmt.sourceKind == "integrated") stmt.periodStart = headlineStart;
    if (stmt.periodEnd.empty()) stmt.periodEnd = maxEnd;
    auto spanIt = epochDay(maxEnd);
    auto startIt = epochDay(headlineStart);
    if (spanIt && startIt) {
        const long long days = *spanIt - *startIt;
        stmt.headlineIsCumulative = (days >= 300);
    }
    if (!longestStart.empty() && longestStart < headlineStart) {
        // A longer year-to-date context exists; headline is the shorter current period.
        stmt.headlineIsCumulative = false;
    }

    stmt.revenue = durationValue({"RevenueFromOperations", "RevenueFromOperationsNet", "RevenueFromOperationsGross",
                                  "Income", "TotalIncome"});
    stmt.expenses = durationValue({"Expenses", "TotalExpenses", "ExpenditureExcludingProvisionsAndContingencies",
                                   "OperatingExpenses"});
    stmt.profitBeforeTax = durationValue({"ProfitBeforeTax", "ProfitLossFromOrdinaryActivitiesBeforeTax",
                                          "ProfitBeforeExtraordinaryItemsAndTax"});
    stmt.netProfit = durationValue({"ProfitLossForPeriod", "ProfitLossForThePeriod", "ProfitLossFromOrdinaryActivitiesAfterTax",
                                    "ProfitLossAfterTax"});
    stmt.epsBasic = durationValue({"BasicEarningsLossPerShareFromContinuingOperations",
                                   "BasicEarningsPerShareFromContinuingOperations", "BasicEarningsLossPerShare",
                                   "BasicEarningsPerShare", "EarningsPerShareBasic",
                                   "BasicEarningsPerShareBeforeExtraordinaryItems",
                                   "BasicEarningsPerShareAfterExtraordinaryItems"});
    stmt.epsDiluted = durationValue({"DilutedEarningsLossPerShareFromContinuingOperations",
                                     "DilutedEarningsPerShareFromContinuingOperations", "DilutedEarningsLossPerShare",
                                     "DilutedEarningsPerShare", "EarningsPerShareDiluted",
                                     "DilutedEarningsPerShareBeforeExtraordinaryItems",
                                     "DilutedEarningsPerShareAfterExtraordinaryItems"});
    stmt.financeCosts = durationValue({"FinanceCosts", "FinanceCost"});
    stmt.depreciation = durationValue({"DepreciationDepletionAndAmortisationExpense", "DepreciationAndAmortisationExpense",
                                       "DepreciationDepreciationAndAmortisationExpense"});
    stmt.assets = instantValue({"Assets"});
    stmt.cashAndCashEquivalents = instantValue({"CashAndCashEquivalents", "CashAndCashEquivalentsAtEndOfPeriod",
                                                "CashAndBalancesWithReserveBankOfIndia",
                                                "CashAndCashEquivalentsCashFlowStatement"});

    if (usedCumulativeDuplicate) {
        stmt.headlineIsCumulative = true;
        const std::string dupNote =
            "old-format XBRL reports current-period and cumulative figures under identical context dates; annual listing uses the cumulative figure";
        stmt.parseNote = stmt.parseNote.empty() ? dupNote : stmt.parseNote + "; " + dupNote;
    }
    if (stmt.xbrlPeriodEnd != stmt.periodEnd) {
        const std::string note = "XBRL headline period " + stmt.xbrlPeriodStart + ".." + stmt.xbrlPeriodEnd +
                                 " differs from listing periodEnd " + stmt.periodEnd;
        stmt.parseNote = stmt.parseNote.empty() ? note : stmt.parseNote + "; " + note;
    }
    meta.recordCount = stmt.facts.size();
    meta.status = DataStatus::Success;
    return true;
}

// ---------------------------------------------------------------------------
// Shareholding pattern
// ---------------------------------------------------------------------------

bool parseShareholdingList(const std::string& body, DatasetMeta& meta, std::vector<ShareholdingReport>& out) {
    out.clear();
    json j;
    std::string perr;
    if (!parseJson(body, j, perr)) {
        fail(meta, perr);
        return false;
    }
    std::vector<json> rows;
    std::string aerr;
    if (!extractArray(j, rows, aerr)) {
        fail(meta, aerr);
        return false;
    }
    for (const json& r : rows) {
        if (!r.is_object()) continue;
        ShareholdingReport rep;
        const std::string rawDate = jsonString(r, "date");
        auto iso = normalizeDate(rawDate);
        rep.periodEnd = iso ? *iso : rawDate;
        rep.broadcastDate = jsonString(r, "broadcastDate");
        rep.submissionDate = jsonString(r, "submissionDate");
        const std::string xbrl = jsonString(r, "xbrl");
        if (looksLikeUrl(xbrl)) rep.xbrlUrl = xbrl;
        rep.recordId = jsonString(r, "recordId");
        rep.companyName = jsonString(r, "name");
        rep.isin = jsonString(r, "isin");
        rep.listingPromoterRaw = jsonString(r, "pr_and_prgrp");
        rep.listingPublicRaw = jsonString(r, "public_val");
        rep.listingEmployeeRaw = jsonString(r, "employeeTrusts");
        rep.revisedRemark = jsonString(r, "revisedRemark");
        if (rep.revisedRemark.empty()) rep.revisedRemark = jsonString(r, "revisionRemark");
        rep.revisedDate = jsonString(r, "revisedDate");
        if (rep.revisedDate.empty()) rep.revisedDate = jsonString(r, "revisionDate");
        const std::string revisedData = toUpper(jsonString(r, "revisedData", "N"));
        const std::string revisedStatus = trim(jsonString(r, "revisedStatus", "-"));
        rep.revised = (revisedData == "Y") || (!revisedStatus.empty() && revisedStatus != "-" && revisedStatus != "N");
        out.push_back(std::move(rep));
    }
    std::stable_sort(out.begin(), out.end(), [](const ShareholdingReport& a, const ShareholdingReport& b) {
        return a.periodEnd > b.periodEnd;
    });
    finish(meta, out.size());
    return true;
}

void groupShareholdingReports(std::vector<ShareholdingReport>& reports) {
    std::map<std::string, std::vector<std::size_t>> groups;
    for (std::size_t i = 0; i < reports.size(); ++i) {
        auto& r = reports[i];
        r.latestForPeriod = true;
        r.supersededByRecordId.clear();
        groups[r.periodEnd].push_back(i);
    }
    for (auto& kv : groups) {
        auto& idxs = kv.second;
        if (idxs.size() <= 1) continue;
        auto rank = [&](std::size_t i) {
            const auto& r = reports[i];
            const std::string stamp = r.revised ? r.submissionDate : r.submissionDate;
            return std::make_tuple(r.revised ? 1 : 0, numericId(r.recordId), stamp);
        };
        std::size_t best = idxs.front();
        for (std::size_t i : idxs) {
            if (rank(i) > rank(best)) best = i;
        }
        for (std::size_t i : idxs) {
            if (i == best) {
                reports[i].latestForPeriod = true;
            } else {
                reports[i].latestForPeriod = false;
                reports[i].supersededByRecordId = reports[best].recordId.empty() ? std::to_string(best) : reports[best].recordId;
            }
        }
    }
}

bool parseShareholdingXbrl(const std::string& xml, DatasetMeta& meta, ShareholdingReport& report) {
    report.xbrlParsed = false;
    report.categories.clear();
    report.summaryCategories.clear();
    report.parseNote.clear();
    report.totalShares.reset();
    pugi::xml_document doc;
    std::string error;
    if (!parseXbrlDocument(xml, doc, error)) {
        fail(meta, error);
        return false;
    }
    const pugi::xml_node root = doc.document_element();
    std::unordered_map<std::string, XbrlContext> contexts;
    for (pugi::xml_node child : root.children()) {
        if (localTail(child.name()) != "context") continue;
        auto ctx = readContext(child);
        if (ctx) contexts[child.attribute("id").value()] = std::move(*ctx);
    }
    struct Acc {
        std::optional<double> shares;
        std::optional<double> percentage;
    };
    std::map<std::string, Acc> byMember;
    for (pugi::xml_node child : root.children()) {
        const pugi::xml_attribute ctxAttr = child.attribute("contextRef");
        if (!ctxAttr) continue;
        auto cit = contexts.find(ctxAttr.value());
        if (cit == contexts.end()) continue;
        const XbrlContext& c = cit->second;
        if (c.dimensionNames.size() != 1 || c.dimensionNames[0] != "CategoryOfShareholdersAxis") continue;
        if (c.memberLabels.empty() || c.memberLabels[0].empty()) continue;
        const std::string factName = xmlLocalName(child.name());
        const std::string valueText = trim(child.text().get());
        if (factName == "ShareholdingAsAPercentageOfTotalNumberOfShares") {
            auto v = parseNumber(valueText);
            if (v) byMember[c.memberLabels[0]].percentage = v;
        } else if (factName == "NumberOfShares") {
            auto v = parseNumber(valueText);
            if (v) byMember[c.memberLabels[0]].shares = v;
        }
    }
    static const std::set<std::string> kSummary = {"ShareholdingPattern", "ShareholdingOfPromoterAndPromoterGroup",
                                                   "PromoterAndPromoterGroup", "PublicShareholding", "NonPromoterNonPublic",
                                                   "EmployeeBenefitsTrusts"};
    for (const auto& kv : byMember) {
        ShareholdingCategory cat;
        cat.category = kv.first;
        cat.categoryLabel = kv.first;
        cat.shares = kv.second.shares;
        cat.percentage = kv.second.percentage;
        if (kSummary.count(kv.first)) report.summaryCategories.push_back(cat);
        report.categories.push_back(cat);
    }
    // Total shares: NumberOfShares of the ShareholdingPattern (total) category when present.
    auto totalIt = byMember.find("ShareholdingPattern");
    if (totalIt != byMember.end() && totalIt->second.shares) report.totalShares = totalIt->second.shares;
    report.xbrlParsed = true;
    meta.recordCount = report.categories.size();
    meta.status = report.categories.empty() ? DataStatus::Empty : DataStatus::Success;
    if (report.categories.empty()) report.parseNote = "no CategoryOfShareholdersAxis contexts found";
    return true;
}

// ---------------------------------------------------------------------------
// Derivatives
// ---------------------------------------------------------------------------

bool parseContractInfo(const std::string& body, DatasetMeta& meta, std::vector<std::string>& expiryDates,
                       std::vector<double>& strikePrices) {
    expiryDates.clear();
    strikePrices.clear();
    json j;
    std::string perr;
    if (!parseJson(body, j, perr)) {
        fail(meta, perr);
        return false;
    }
    if (!j.is_object()) {
        fail(meta, "contract info payload is not a JSON object");
        return false;
    }
    const json& exp = objField(j, "expiryDates");
    if (!exp.is_array()) {
        fail(meta, "contract info payload has no 'expiryDates' array");
        return false;
    }
    for (const json& e : exp) {
        if (e.is_string() && !e.get<std::string>().empty()) expiryDates.push_back(e.get<std::string>());
    }
    const json& strikes = j.contains("strikePrice") ? objField(j, "strikePrice") : objField(j, "strikePrices");
    if (strikes.is_array()) {
        for (const json& s : strikes) {
            auto v = jsonNumber(s);
            if (v) strikePrices.push_back(*v);
        }
    }
    std::sort(strikePrices.begin(), strikePrices.end());
    meta.recordCount = expiryDates.size();
    meta.status = expiryDates.empty() ? DataStatus::Empty : DataStatus::Success;
    return true;
}

namespace {

OptionLeg parseOptionLeg(const json& leg, const char* type, const std::string& fallbackUnderlying) {
    OptionLeg o;
    o.identifier = jsonString(leg, "identifier");
    o.expiryDate = jsonString(leg, "expiryDate");
    o.optionType = jsonString(leg, "optionType");
    if (o.optionType.empty()) o.optionType = type;
    o.underlying = jsonString(leg, "underlying", fallbackUnderlying);
    o.lastPrice = jsonOptDouble(leg, "lastPrice");
    o.change = jsonOptDouble(leg, "change");
    o.pChange = jsonOptDouble(leg, "pChange");
    if (!o.pChange) o.pChange = jsonOptDouble(leg, "PChange");
    o.openInterest = jsonOptDouble(leg, "openInterest");
    o.changeInOpenInterest = jsonOptDouble(leg, "changeinOpenInterest");
    o.pChangeInOpenInterest = jsonOptDouble(leg, "pchangeinOpenInterest");
    o.totalTradedVolume = jsonOptDouble(leg, "totalTradedVolume");
    o.impliedVolatility = jsonOptDouble(leg, "impliedVolatility");
    o.strikePrice = jsonOptDouble(leg, "strikePrice");
    o.underlyingValue = jsonOptDouble(leg, "underlyingValue");
    o.buyPrice1 = jsonOptDouble(leg, "buyPrice1");
    o.buyQuantity1 = jsonOptDouble(leg, "buyQuantity1");
    o.sellPrice1 = jsonOptDouble(leg, "sellPrice1");
    o.sellQuantity1 = jsonOptDouble(leg, "sellQuantity1");
    o.totalBuyQuantity = jsonOptDouble(leg, "totalBuyQuantity");
    o.totalSellQuantity = jsonOptDouble(leg, "totalSellQuantity");
    return o;
}

}  // namespace

bool parseOptionChain(const std::string& body, const std::string& symbol, const std::string& instrumentKind,
                      const std::string& expiryRequested, DatasetMeta& meta, OptionChain& out) {
    json j;
    std::string perr;
    if (!parseJson(body, j, perr)) {
        fail(meta, perr);
        return false;
    }
    const json& records = objField(j, "records");
    if (!records.is_object() || !objField(records, "data").is_array()) {
        fail(meta, "option chain payload has no records.data array");
        return false;
    }
    out = OptionChain{};
    out.symbol = symbol;
    out.instrumentKind = instrumentKind;
    out.expiryDate = expiryRequested;
    out.timestamp = jsonString(records, "timestamp");
    out.underlyingValue = jsonOptDouble(records, "underlyingValue");
    if (objField(records, "expiryDates").is_array()) {
        for (const json& e : objField(records, "expiryDates")) {
            if (e.is_string()) out.expiryDates.push_back(e.get<std::string>());
        }
    }
    if (objField(records, "strikePrices").is_array()) {
        for (const json& s : objField(records, "strikePrices")) {
            auto v = jsonNumber(s);
            if (v) out.strikePrices.push_back(*v);
        }
    }
    std::size_t skipped = 0;
    for (const json& r : objField(records, "data")) {
        if (!r.is_object()) {
            ++skipped;
            continue;
        }
        auto strike = jsonOptDouble(r, "strikePrice");
        if (!strike) {
            ++skipped;
            continue;
        }
        OptionChainRow row;
        row.strikePrice = *strike;
        const json& ce = objField(r, "CE");
        const json& pe = objField(r, "PE");
        if (ce.is_object()) {
            row.hasCe = true;
            row.ce = parseOptionLeg(ce, "CE", symbol);
        }
        if (pe.is_object()) {
            row.hasPe = true;
            row.pe = parseOptionLeg(pe, "PE", symbol);
        }
        out.rows.push_back(std::move(row));
    }
    std::sort(out.rows.begin(), out.rows.end(),
              [](const OptionChainRow& a, const OptionChainRow& b) { return a.strikePrice < b.strikePrice; });
    const json& ceTot = objField(objField(j, "filtered"), "CE");
    const json& peTot = objField(objField(j, "filtered"), "PE");
    out.totalCeOpenInterest = jsonOptDouble(ceTot, "totOI");
    out.totalCeVolume = jsonOptDouble(ceTot, "totVol");
    out.totalPeOpenInterest = jsonOptDouble(peTot, "totOI");
    out.totalPeVolume = jsonOptDouble(peTot, "totVol");

    meta.recordCount = out.rows.size();
    meta.dataAsOf = out.timestamp;
    out.meta = meta;
    if (skipped > 0 && out.rows.empty()) {
        fail(meta, "all option chain rows lacked strikePrice");
        out.meta = meta;
        return false;
    }
    if (skipped > 0) {
        meta.status = DataStatus::Partial;
        meta.notes = std::to_string(skipped) + " option chain rows without strikePrice skipped";
    } else {
        meta.status = out.rows.empty() ? DataStatus::Empty : DataStatus::Success;
    }
    out.meta = meta;
    return true;
}

bool parseDerivativeQuotes(const std::string& body, DatasetMeta& meta, std::vector<FnoContractQuote>& out,
                           std::string& timestamp) {
    out.clear();
    timestamp.clear();
    json j;
    std::string perr;
    if (!parseJson(body, j, perr)) {
        fail(meta, perr);
        return false;
    }
    if (!j.is_object() || !objField(j, "data").is_array()) {
        fail(meta, "derivatives payload has no 'data' array");
        return false;
    }
    timestamp = jsonString(j, "timestamp");
    for (const json& r : objField(j, "data")) {
        if (!r.is_object()) continue;
        FnoContractQuote q;
        q.identifier = jsonString(r, "identifier");
        q.instrumentType = jsonString(r, "instrumentType");
        q.expiryDate = jsonString(r, "expiryDate");
        q.optionType = jsonString(r, "optionType");
        q.underlying = jsonString(r, "underlying");
        q.strikePrice = jsonOptDouble(r, "strikePrice");
        q.lastPrice = jsonOptDouble(r, "lastPrice");
        q.change = jsonOptDouble(r, "change");
        q.openPrice = jsonOptDouble(r, "openPrice");
        q.highPrice = jsonOptDouble(r, "highPrice");
        q.lowPrice = jsonOptDouble(r, "lowPrice");
        q.closePrice = jsonOptDouble(r, "closePrice");
        q.openInterest = jsonOptDouble(r, "openInterest");
        q.changeInOpenInterest = jsonOptDouble(r, "changeinOpenInterest");
        out.push_back(std::move(q));
    }
    if (!out.empty()) meta.dataAsOf = timestamp;
    finish(meta, out.size());
    return true;
}

}  // namespace stockdata::nse
