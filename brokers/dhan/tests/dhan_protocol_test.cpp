// Self-contained Dhan protocol tests (no network, no test framework).
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "DhanProtocol.h"

using namespace vc::brokers::dhan;

namespace {

int g_failures = 0;

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            ++g_failures;                                                      \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
        }                                                                      \
    } while (0)

void putU16(std::vector<std::byte>& buffer, std::size_t offset, std::uint16_t value) {
    buffer[offset] = static_cast<std::byte>(value & 0xffu);
    buffer[offset + 1] = static_cast<std::byte>((value >> 8u) & 0xffu);
}

void putU32(std::vector<std::byte>& buffer, std::size_t offset, std::uint32_t value) {
    for (int i = 0; i < 4; ++i)
        buffer[offset + static_cast<std::size_t>(i)] =
            static_cast<std::byte>((value >> (8 * i)) & 0xffu);
}

void putF32(std::vector<std::byte>& buffer, std::size_t offset, float value) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    putU32(buffer, offset, bits);
}

void putHeader(std::vector<std::byte>& buffer, std::uint8_t code, std::uint16_t length,
               std::uint8_t segment, std::int32_t securityId) {
    buffer[0] = static_cast<std::byte>(code);
    putU16(buffer, 1, length);
    buffer[3] = static_cast<std::byte>(segment);
    putU32(buffer, 4, static_cast<std::uint32_t>(securityId));
}

std::vector<std::byte> tickerPacket(float ltp, std::uint32_t ltt) {
    std::vector<std::byte> packet(16);
    putHeader(packet, 2, 16, 1, 2885);
    putF32(packet, 8, ltp);
    putU32(packet, 12, ltt);
    return packet;
}

std::vector<std::byte> quotePacket() {
    std::vector<std::byte> packet(50);
    putHeader(packet, 4, 50, 1, 2885);
    putF32(packet, 8, 101.25f);
    putU16(packet, 12, 7);
    putU32(packet, 14, 1700000001u);
    putF32(packet, 18, 100.75f);
    putU32(packet, 22, 123456u);
    putU32(packet, 26, 500u);
    putU32(packet, 30, 600u);
    putF32(packet, 34, 99.0f);
    putF32(packet, 38, 98.5f);
    putF32(packet, 42, 102.0f);
    putF32(packet, 46, 97.5f);
    return packet;
}

std::vector<std::byte> fullPacket() {
    std::vector<std::byte> packet(162);
    putHeader(packet, 8, 162, 1, 2885);
    putF32(packet, 8, 100.5f);
    putU16(packet, 12, 3);
    putU32(packet, 14, 1700000002u);
    putF32(packet, 18, 100.1f);
    putU32(packet, 22, 9000u);
    putU32(packet, 26, 2000u);
    putU32(packet, 30, 2100u);
    putU32(packet, 34, 4321u);
    putU32(packet, 38, 5000u);
    putU32(packet, 42, 4000u);
    putF32(packet, 46, 99.5f);
    putF32(packet, 50, 98.0f);
    putF32(packet, 54, 101.0f);
    putF32(packet, 58, 97.0f);

    const std::size_t depth = 62;
    for (std::size_t i = 0; i < kMaxDepthLevels; ++i) {
        const std::size_t level = depth + i * 20;
        putU32(packet, level, static_cast<std::uint32_t>(10 + i));
        putU32(packet, level + 4, static_cast<std::uint32_t>(20 + i));
        putU16(packet, level + 8, static_cast<std::uint16_t>(2 + i));
        putU16(packet, level + 10, static_cast<std::uint16_t>(3 + i));
        putF32(packet, level + 12, 100.0f - static_cast<float>(i) * 0.5f);
        putF32(packet, level + 16, 100.5f + static_cast<float>(i) * 0.5f);
    }
    return packet;
}

std::vector<std::byte> oiPacket() {
    std::vector<std::byte> packet(12);
    putHeader(packet, 5, 12, 1, 2885);
    putU32(packet, 8, 7777u);
    return packet;
}

std::vector<std::byte> previousClosePacket() {
    std::vector<std::byte> packet(16);
    putHeader(packet, 6, 16, 1, 2885);
    putF32(packet, 8, 96.5f);
    putU32(packet, 12, 1111u);
    return packet;
}

std::vector<std::byte> disconnectPacket() {
    std::vector<std::byte> packet(10);
    putHeader(packet, 50, 10, 0, 0);
    putU16(packet, 8, 807);
    return packet;
}

struct VisitState {
    int count = 0;
    std::vector<std::uint8_t> codes;
};

bool visit(void* context, const FeedPacket& packet) {
    auto* state = static_cast<VisitState*>(context);
    ++state->count;
    state->codes.push_back(packet.code);
    return true;
}

const char* kCsv =
    "EXCH_ID,SEGMENT,SECURITY_ID,ISIN,INSTRUMENT,UNDERLYING_SECURITY_ID,"
    "UNDERLYING_SYMBOL,SYMBOL_NAME,DISPLAY_NAME,INSTRUMENT_TYPE,SERIES,"
    "LOT_SIZE,SM_EXPIRY_DATE,STRIKE_PRICE,OPTION_TYPE,TICK_SIZE\n"
    "NSE,I,13,NA,INDEX,13,NIFTY,NIFTY,Nifty 50,INDEX,NA,1,0001-01-01,0.00000,XX,0.05\n"
    "NSE,E,2885,INE002A01018,EQUITY,2885,RELIANCE,RELIANCE,Reliance Industries,EQ,EQ,1,"
    "0001-01-01,0.00000,XX,0.05\n"
    "NSE,D,100000,NA,OPTIDX,13,NIFTY,NIFTY24JAN25000CE,NIFTY 24 JAN 25000 CE,OP,OP,50,"
    "2024-01-25,25000.00000,CE,0.05\n"
    "MCX,M,559933,NA,FUTCOM,114,GOLD,GOLD24FEB,GOLD 24 FEB FUT,FUTCOM,FUT,100,"
    "2024-02-05,0.00000,XX,1.0\n";

} // namespace

int main() {
    // ---- segments ---------------------------------------------------------
    CHECK(parseSegment("NSE_EQ") == Segment::NseEq);
    CHECK(parseSegment("NFO") == Segment::NseFno);
    CHECK(parseSegment("BSE") == Segment::BseEq);
    CHECK(parseSegment("MCX") == Segment::McxComm);
    CHECK(!parseSegment("unknown").has_value());
    CHECK(segmentName(Segment::McxComm) == std::string_view("MCX_COMM"));
    CHECK(segmentFromCode(0) == Segment::IdxI);
    CHECK(segmentFromCode(8) == Segment::BseFno);
    CHECK(!segmentFromCode(6).has_value());
    CHECK(wireKey(Segment::NseEq, "2885") == "1:2885");

    // ---- binary packets ---------------------------------------------------
    FeedPacket packet;
    CHECK(decodePacket(tickerPacket(100.5f, 1700000000u), packet));
    CHECK(packet.code == 2);
    CHECK(packet.length == 16);
    CHECK(packet.segmentCode == 1);
    CHECK(packet.securityId == 2885);
    CHECK(std::fabs(packet.ltp - 100.5) < 1e-6);
    CHECK(packet.lastTradeTime == 1700000000);

    CHECK(decodePacket(quotePacket(), packet));
    CHECK(packet.code == 4);
    CHECK(std::fabs(packet.ltp - 101.25) < 1e-6);
    CHECK(packet.lastTradeQuantity == 7);
    CHECK(packet.volume == 123456);
    CHECK(packet.totalBuyQuantity == 600);
    CHECK(std::fabs(packet.high - 102.0) < 1e-6);

    CHECK(decodePacket(fullPacket(), packet));
    CHECK(packet.code == 8);
    CHECK(std::fabs(packet.ltp - 100.5) < 1e-6);
    CHECK(packet.openInterest == 4321);
    CHECK(packet.oiDayHigh == 5000);
    CHECK(packet.depthLevels == kMaxDepthLevels);
    CHECK(std::fabs(packet.depth[0].bidPrice - 100.0) < 1e-6);
    CHECK(std::fabs(packet.depth[0].askPrice - 100.5) < 1e-6);
    CHECK(packet.depth[4].bidSize == 14.0);
    CHECK(packet.depth[4].bidOrders == 6);

    vc::brokers::common::DepthBook book;
    applyDepth(book, packet);
    CHECK(book.bidLevels() == 5);
    CHECK(book.askLevels() == 5);
    CHECK(std::fabs(book.bids().front().price - 100.0) < 1e-6);
    CHECK(std::fabs(book.asks().front().price - 100.5) < 1e-6);
    CHECK(book.bids().front().size == 10.0);
    CHECK(book.asks().front().orders == 3);

    CHECK(decodePacket(oiPacket(), packet));
    CHECK(packet.code == 5);
    CHECK(packet.openInterest == 7777);

    CHECK(decodePacket(previousClosePacket(), packet));
    CHECK(packet.code == 6);
    CHECK(std::fabs(packet.previousClose - 96.5) < 1e-6);

    CHECK(decodePacket(disconnectPacket(), packet));
    CHECK(packet.code == 50);
    CHECK(packet.disconnectCode == 807);

    std::vector<std::byte> frame = tickerPacket(1.0f, 10u);
    const auto extra = oiPacket();
    frame.insert(frame.end(), extra.begin(), extra.end());
    VisitState state;
    CHECK(decodePackets(frame, &visit, &state));
    CHECK(state.count == 2);
    CHECK(state.codes.size() == 2 && state.codes[0] == 2 && state.codes[1] == 5);

    // ---- control frames ---------------------------------------------------
    const std::vector<std::pair<Segment, std::string>> instruments{
        {Segment::NseEq, "2885"}, {Segment::NseFno, "100000"}};
    const std::string subscribe = subscribeMessage(instruments, true, true);
    CHECK(subscribe.find("\"RequestCode\":21") != std::string::npos);
    CHECK(subscribe.find("\"InstrumentCount\":2") != std::string::npos);
    CHECK(subscribe.find("\"ExchangeSegment\":\"NSE_EQ\"") != std::string::npos);
    CHECK(subscribe.find("\"SecurityId\":\"100000\"") != std::string::npos);
    CHECK(subscribeMessage(instruments, false, true).find("\"RequestCode\":22") !=
          std::string::npos);
    CHECK(disconnectMessage() == "{\"RequestCode\":12}");
    CHECK(urlEncode("a b+c") == "a%20b%2Bc");

    // ---- dates ------------------------------------------------------------
    const std::int64_t janFirst = parseDateToNs("2024-01-01");
    CHECK(janFirst > 0);
    CHECK(formatDateIst(janFirst) == "2024-01-01");
    CHECK(formatDateUtc(janFirst) == "2024-01-01");
    CHECK(formatDateIst(janFirst + 20ll * 3600 * 1'000'000'000ll) == "2024-01-02");
    CHECK(formatDateUtc(janFirst + 20ll * 3600 * 1'000'000'000ll) == "2024-01-01");
    CHECK(parseDateToNs("not-a-date") == 0);

    const std::int64_t istTime = parseDateTimeIst("01/02/2024 09:15:00");
    CHECK(istTime == parseDateToNs("2024-02-01") +
                          (3ll * 3600 + 45ll * 60) * 1'000'000'000ll);
    CHECK(parseDateTimeIst("") == 0);

    // ---- resolutions ------------------------------------------------------
    CHECK(!chooseResolution(30).has_value());
    const auto oneMinute = chooseResolution(60);
    CHECK(oneMinute && oneMinute->intraday && oneMinute->native &&
          oneMinute->intervalMinutes == 1);
    const auto twoMinutes = chooseResolution(120);
    CHECK(twoMinutes && twoMinutes->intraday && !twoMinutes->native &&
          twoMinutes->intervalMinutes == 1);
    const auto fifteen = chooseResolution(900);
    CHECK(fifteen && fifteen->native && fifteen->intervalMinutes == 15);
    const auto hourly = chooseResolution(3600);
    CHECK(hourly && hourly->native && hourly->intervalMinutes == 60);
    const auto daily = chooseResolution(86'400);
    CHECK(daily && !daily->intraday && daily->native);
    const auto weekly = chooseResolution(7 * 86'400);
    CHECK(weekly && !weekly->intraday && !weekly->native);

    // ---- instrument master ------------------------------------------------
    std::vector<InstrumentRecord> records;
    CHECK(parseInstrumentCsv(kCsv, records));
    CHECK(records.size() == 4);
    if (records.size() == 4) {
        CHECK(records[0].isIndex);
        CHECK(records[0].instrument.id == "13");
        CHECK(records[0].instrument.symbol == "NIFTY");
        CHECK(records[0].segment == Segment::IdxI);

        CHECK(records[1].instrumentType == "EQUITY");
        CHECK(records[1].instrument.id == "2885");
        CHECK(records[1].underlyingCode == "RELIANCE");

        CHECK(records[2].isOption);
        CHECK(records[2].right == vc::OptionRight::Call);
        CHECK(records[2].strike == 25000.0);
        CHECK(records[2].expiryNs == parseDateToNs("2024-01-25"));
        CHECK(records[2].instrument.contractMultiplier == 50.0);
        CHECK(records[2].segment == Segment::NseFno);

        CHECK(records[3].isFuture);
        CHECK(records[3].instrument.id == "559933");
        CHECK(records[3].segment == Segment::McxComm);
    }

    CHECK(underlyingCode("NSE:RELIANCE-EQ") == "RELIANCE");
    CHECK(underlyingCode("NIFTY 50") == "NIFTY");
    CHECK(underlyingCode("NIFTY BANK") == "BANKNIFTY");
    CHECK(formatStrikeCompact(25000.0) == "25000");
    CHECK(formatStrikeCompact(25000.5) == "25000.5");
    CHECK(formatStrikeCompact(0.0) == "0");

    if (g_failures == 0) std::printf("dhan protocol tests passed\n");
    return g_failures == 0 ? 0 : 1;
}
