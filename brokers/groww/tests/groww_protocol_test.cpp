// Self-contained Groww protocol tests (no network, no test framework).
//
// Covers the deterministic pieces of GrowwProtocol: exchange/segment
// normalization, Groww symbol keys, IST date helpers, history interval
// selection, the instrument-master CSV parser and the login checksum.
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#include "GrowwProtocol.h"

using namespace vc::brokers::groww;

namespace {

int g_failures = 0;

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            ++g_failures;                                                      \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
        }                                                                      \
    } while (0)

#define CHECK_EQ(actual, expected)                                             \
    do {                                                                       \
        const auto& a_ = (actual);                                             \
        const auto& e_ = (expected);                                           \
        if (!(a_ == e_)) {                                                     \
            ++g_failures;                                                      \
            std::printf("FAIL %s:%d: %s == %s\n", __FILE__, __LINE__, #actual, \
                        #expected);                                            \
        }                                                                      \
    } while (0)

std::string joinCsv(const std::vector<std::string>& fields) {
    std::string line;
    for (std::size_t i = 0; i < fields.size(); ++i) {
        if (i != 0) line.push_back(',');
        line += fields[i];
    }
    return line;
}

const std::vector<std::string>& header() {
    static const std::vector<std::string> value = {
        "exchange", "exchange_token", "trading_symbol", "groww_symbol",
        "name", "instrument_type", "segment", "series", "isin",
        "underlying_symbol", "underlying_exchange_token", "expiry_date",
        "strike_price", "lot_size", "tick_size", "freeze_quantity",
        "is_reserved", "buy_allowed", "sell_allowed",
    };
    return value;
}

std::string makeInstrumentCsv() {
    std::string csv = joinCsv(header()) + "\n";
    csv += joinCsv({"NSE", "2885", "RELIANCE", "NSE-RELIANCE",
                    "Reliance Industries", "EQ", "CASH", "EQ",
                    "INE002A01018", "", "", "", "", "1", "0.1", "", "", "1",
                    "1"}) + "\n";
    csv += joinCsv({"NSE", "NIFTY", "NIFTY", "NSE-NIFTY", "NIFTY 50", "IDX",
                    "CASH", "", "NIFTY", "", "", "", "", "", "", "", "", "0",
                    "0"}) + "\n";
    csv += joinCsv({"NSE", "12345", "NIFTY25SEP24650CE",
                    "NSE-NIFTY-25Sep25-24650-CE", "", "CE", "FNO", "", "",
                    "NIFTY", "26000", "2025-09-25", "24650", "75", "0.05",
                    "1800", "0", "1", "1"}) + "\n";
    csv += joinCsv({"NSE", "12400", "NIFTY25SEP24650FUT",
                    "NSE-NIFTY-25Sep25-FUT", "", "FUT", "FNO", "", "", "NIFTY",
                    "26000", "2025-09-25", "-0.01", "75", "0.05", "1800", "0",
                    "1", "1"}) + "\n";
    // Rows the parser must skip: unknown type, and a missing groww symbol.
    csv += joinCsv({"NSE", "1", "BOND1", "NSE-BOND1", "", "BOND", "CASH", "",
                    "", "", "", "", "", "", "", "", "", "0", "0"}) + "\n";
    csv += joinCsv({"NSE", "2", "NOSYMBOL", "", "", "EQ", "CASH", "", "", "",
                    "", "", "", "", "", "", "", "0", "0"}) + "\n";
    return csv;
}

void testSegmentsAndExchanges() {
    CHECK(parseSegment("CASH") == Segment::Cash);
    CHECK(parseSegment("FNO") == Segment::Fno);
    CHECK(parseSegment("NSE_EQ") == Segment::Cash);
    CHECK(parseSegment("equity") == Segment::Cash);
    CHECK(parseSegment("NFO") == Segment::Fno);
    CHECK(parseSegment("BSE_FO") == Segment::Fno);
    CHECK(!parseSegment("BOND").has_value());

    CHECK_EQ(std::string(segmentName(Segment::Cash)), std::string("CASH"));
    CHECK_EQ(std::string(segmentName(Segment::Fno)), std::string("FNO"));

    CHECK_EQ(canonicalExchange("nse"), std::string("NSE"));
    CHECK_EQ(canonicalExchange("NFO"), std::string("NSE"));
    CHECK_EQ(canonicalExchange("BSE_FO"), std::string("BSE"));
    CHECK_EQ(canonicalExchange("MCX"), std::string("MCX"));
    CHECK_EQ(canonicalExchange(""), std::string(""));

    CHECK(isDerivativeType("CE"));
    CHECK(isDerivativeType("pe"));
    CHECK(isDerivativeType("FUT"));
    CHECK(isDerivativeType("FNO"));
    CHECK(!isDerivativeType("EQ"));
    CHECK(!isDerivativeType("IDX"));
}

void testKeysAndEncoding() {
    CHECK_EQ(ltpKey("nse", "RELIANCE"), std::string("NSE_RELIANCE"));
    CHECK_EQ(ltpKey("BSE", "SENSEX"), std::string("BSE_SENSEX"));
    CHECK_EQ(quoteKey("NSE", "RELIANCE"), std::string("NSE:RELIANCE"));

    CHECK_EQ(urlEncode("NSE-NIFTY-25Sep25-24650-CE"),
             std::string("NSE-NIFTY-25Sep25-24650-CE"));
    CHECK_EQ(urlEncode("a b"), std::string("a%20b"));
    CHECK_EQ(urlEncode("a+b"), std::string("a%2Bb"));
    CHECK_EQ(urlEncode("A_z.1~"), std::string("A_z.1~"));
}

void testDates() {
    CHECK_EQ(formatDateUtc(parseDateToNs("2026-01-26")), std::string("2026-01-26"));
    CHECK_EQ(formatDateUtc(parseDateToNs("2024-02-29")), std::string("2024-02-29"));
    CHECK_EQ(parseDateToNs("2023-02-29"), 0);
    CHECK_EQ(parseDateToNs("not-a-date"), 0);

    const std::int64_t istMidnight = parseDateTimeIst("2026-01-26 00:00:00");
    const std::int64_t offsetMidnight = parseIsoTimestamp("2026-01-26T00:00:00+05:30");
    const std::int64_t utcMidnight = parseIsoTimestamp("2026-01-25T18:30:00Z");
    CHECK(istMidnight > 0);
    CHECK_EQ(istMidnight, offsetMidnight);
    CHECK_EQ(istMidnight, utcMidnight);
    CHECK_EQ(formatDateTimeIst(istMidnight), std::string("2026-01-26 00:00:00"));

    // A bare wall-clock string is IST, not UTC.
    CHECK_EQ(parseIsoTimestamp("2026-01-26 00:00:00"), istMidnight);

    CHECK_EQ(parseEpochMillis("1730000000000"), 1'730'000'000'000ll * 1'000'000ll);
    CHECK_EQ(parseEpochMillis("1730000000"), 1'730'000'000ll * 1'000'000'000ll);
    CHECK_EQ(parseEpochMillis(""), 0);
    CHECK_EQ(parseEpochMillis("0"), 0);
}

void testResolutions() {
    const auto oneMinute = chooseResolution(60);
    CHECK(oneMinute.has_value());
    CHECK_EQ(oneMinute->intervalName, std::string("1minute"));
    CHECK_EQ(oneMinute->maxDaysPerRequest, 29);
    CHECK(oneMinute->native);
    CHECK(oneMinute->intraday);

    const auto fiveMinute = chooseResolution(300);
    CHECK(fiveMinute.has_value());
    CHECK_EQ(fiveMinute->intervalName, std::string("5minute"));
    CHECK(fiveMinute->native);

    const auto tenMinute = chooseResolution(600);
    CHECK(tenMinute.has_value());
    CHECK_EQ(tenMinute->intervalName, std::string("10minute"));
    CHECK_EQ(tenMinute->maxDaysPerRequest, 89);
    CHECK(tenMinute->native);

    // 20 minutes is not a Groww interval; the nearest lower one is used and the
    // adapter re-buckets.
    const auto twentyMinute = chooseResolution(1'200);
    CHECK(twentyMinute.has_value());
    CHECK_EQ(twentyMinute->intervalName, std::string("15minute"));
    CHECK_EQ(twentyMinute->sourceSeconds, 900);
    CHECK_EQ(twentyMinute->requestedSeconds, 1'200);
    CHECK(!twentyMinute->native);

    const auto oneHour = chooseResolution(3'600);
    CHECK(oneHour.has_value());
    CHECK_EQ(oneHour->intervalName, std::string("1hour"));
    CHECK_EQ(oneHour->maxDaysPerRequest, 179);

    const auto oneDay = chooseResolution(86'400);
    CHECK(oneDay.has_value());
    CHECK_EQ(oneDay->intervalName, std::string("1day"));
    CHECK(!oneDay->intraday);

    const auto oneWeek = chooseResolution(604'800);
    CHECK(oneWeek.has_value());
    CHECK_EQ(oneWeek->intervalName, std::string("1week"));

    CHECK(!chooseResolution(30).has_value());
    CHECK(!chooseResolution(0).has_value());
}

void testSymbolsAndChecksum() {
    CHECK_EQ(formatStrikeCompact(24'650.0), std::string("24650"));
    CHECK_EQ(formatStrikeCompact(24'650.5), std::string("24650.5"));
    CHECK_EQ(formatStrikeCompact(0.0), std::string("0"));

    CHECK_EQ(underlyingCode("NSE-NIFTY-25Sep25-24650-CE"), std::string("NIFTY"));
    CHECK_EQ(underlyingCode("NSE-NIFTY-30Sep25-FUT"), std::string("NIFTY"));
    CHECK_EQ(underlyingCode("NSE:BANKNIFTY"), std::string("BANKNIFTY"));
    CHECK_EQ(underlyingCode("RELIANCE-EQ"), std::string("RELIANCE"));
    CHECK_EQ(underlyingCode("NIFTY 50"), std::string("NIFTY"));
    CHECK_EQ(underlyingCode("FINNIFTY"), std::string("FINNIFTY"));
    CHECK_EQ(underlyingCode("MIDCPNIFTY"), std::string("MIDCPNIFTY"));

    CHECK_EQ(sha256Hex("abc"),
             std::string("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    CHECK_EQ(sha256Hex(""),
             std::string("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
}

void testInstrumentCsv() {
    const std::string csv = makeInstrumentCsv();

    std::vector<InstrumentRecord> records;
    CHECK(parseInstrumentCsv(csv, records));
    CHECK_EQ(records.size(), std::size_t(4));
    if (records.size() != 4) return;

    const auto& equity = records[0];
    CHECK_EQ(equity.instrument.id, std::string("NSE-RELIANCE"));
    CHECK_EQ(equity.instrument.symbol, std::string("RELIANCE"));
    CHECK_EQ(equity.instrument.exchange, std::string("NSE"));
    CHECK_EQ(equity.segment, std::string("CASH"));
    CHECK_EQ(equity.instrumentType, std::string("EQ"));
    CHECK_EQ(equity.exchangeToken, std::string("2885"));
    CHECK(!equity.isOption);
    CHECK(!equity.isFuture);
    CHECK(!equity.isIndex);
    CHECK(std::abs(equity.instrument.contractMultiplier - 1.0) < 1e-9);

    const auto& index = records[1];
    CHECK_EQ(index.instrument.id, std::string("NSE-NIFTY"));
    CHECK(index.isIndex);
    CHECK(index.instrument.isIndex);
    CHECK(index.instrument.supportsOptions);
    CHECK_EQ(index.exchangeToken, std::string("NIFTY"));
    CHECK_EQ(index.underlyingCode, std::string("NIFTY"));

    const auto& call = records[2];
    CHECK_EQ(call.instrument.id, std::string("NSE-NIFTY-25Sep25-24650-CE"));
    CHECK(call.isOption);
    CHECK(!call.isFuture);
    CHECK(call.right == vc::OptionRight::Call);
    CHECK_EQ(call.segment, std::string("FNO"));
    CHECK_EQ(call.underlyingCode, std::string("NIFTY"));
    CHECK(std::abs(call.strike - 24'650.0) < 1e-9);
    CHECK(call.expiryNs > 0);
    CHECK_EQ(formatDateUtc(call.expiryNs), std::string("2025-09-25"));
    CHECK(std::abs(call.instrument.contractMultiplier - 75.0) < 1e-9);

    const auto& future = records[3];
    CHECK_EQ(future.instrument.id, std::string("NSE-NIFTY-25Sep25-FUT"));
    CHECK(future.isFuture);
    CHECK(!future.isOption);
    CHECK_EQ(future.segment, std::string("FNO"));
    CHECK(std::abs(future.strike) < 1e-9);

    // A UTF-8 BOM is tolerated and the same rows are produced.
    std::vector<InstrumentRecord> withBom;
    const std::string bom = std::string("\xEF\xBB\xBF") + csv;
    CHECK(parseInstrumentCsv(bom, withBom));
    CHECK_EQ(withBom.size(), std::size_t(4));

    // Header only is not a usable master.
    std::vector<InstrumentRecord> empty;
    CHECK(!parseInstrumentCsv(joinCsv(header()) + "\n", empty));
    CHECK(empty.empty());
}

} // namespace

int main() {
    testSegmentsAndExchanges();
    testKeysAndEncoding();
    testDates();
    testResolutions();
    testSymbolsAndChecksum();
    testInstrumentCsv();

    if (g_failures == 0) {
        std::printf("groww_protocol_test: all checks passed\n");
        return 0;
    }
    std::printf("groww_protocol_test: %d failure(s)\n", g_failures);
    return 1;
}
