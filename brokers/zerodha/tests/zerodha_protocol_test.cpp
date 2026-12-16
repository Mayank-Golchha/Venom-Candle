// Self-contained Zerodha protocol tests (no network, no test framework).
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#include "ZerodhaProtocol.h"

using namespace vc::brokers::zerodha;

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
    buffer[offset] = static_cast<std::byte>((value >> 8u) & 0xffu);
    buffer[offset + 1] = static_cast<std::byte>(value & 0xffu);
}

void putU32(std::vector<std::byte>& buffer, std::size_t offset, std::uint32_t value) {
    buffer[offset] = static_cast<std::byte>((value >> 24u) & 0xffu);
    buffer[offset + 1] = static_cast<std::byte>((value >> 16u) & 0xffu);
    buffer[offset + 2] = static_cast<std::byte>((value >> 8u) & 0xffu);
    buffer[offset + 3] = static_cast<std::byte>(value & 0xffu);
}

std::vector<std::byte> ltpPacket(std::uint32_t token, std::int32_t pricePaise) {
    std::vector<std::byte> packet(8);
    putU32(packet, 0, token);
    putU32(packet, 4, static_cast<std::uint32_t>(pricePaise));
    return packet;
}

struct DepthEntry {
    std::uint32_t quantity;
    std::uint32_t pricePaise;
    std::uint16_t orders;
};

std::vector<std::byte> fullPacket(std::uint32_t token, const std::array<DepthEntry, 10>& depth) {
    std::vector<std::byte> packet(184);
    putU32(packet, 0, token);
    putU32(packet, 4, 12'345);  // LTP 123.45
    putU32(packet, 8, 7);       // LTQ
    putU32(packet, 12, 12'300); // ATP 123.00
    putU32(packet, 16, 100'000);
    putU32(packet, 20, 5'000);
    putU32(packet, 24, 6'000);
    putU32(packet, 28, 12'000); // open
    putU32(packet, 32, 12'500); // high
    putU32(packet, 36, 11'900); // low
    putU32(packet, 40, 12'100); // previous close
    putU32(packet, 44, 1'700'000'000u);
    putU32(packet, 48, 42); // OI
    putU32(packet, 52, 50);
    putU32(packet, 56, 30);
    putU32(packet, 60, 1'700'000'005u);
    for (std::size_t i = 0; i < depth.size(); ++i) {
        const std::size_t offset = 64 + i * 12;
        putU32(packet, offset, depth[i].quantity);
        putU32(packet, offset + 4, depth[i].pricePaise);
        putU16(packet, offset + 8, depth[i].orders);
        putU16(packet, offset + 10, 0);
    }
    return packet;
}

std::vector<std::byte> indexFullPacket(std::uint32_t token, std::uint32_t timestamp) {
    std::vector<std::byte> packet(32);
    putU32(packet, 0, token);
    putU32(packet, 4, 20'000); // LTP 200.00
    putU32(packet, 8, 20'500); // high
    putU32(packet, 12, 19'000);
    putU32(packet, 16, 19'500);
    putU32(packet, 20, 19'200); // previous close
    putU32(packet, 24, 800);    // change (unused)
    putU32(packet, 28, timestamp);
    return packet;
}

std::vector<std::byte> frameOf(const std::vector<std::vector<std::byte>>& packets) {
    std::vector<std::byte> frame;
    frame.resize(2);
    putU16(frame, 0, static_cast<std::uint16_t>(packets.size()));
    for (const auto& packet : packets) {
        const std::size_t lengthOffset = frame.size();
        frame.resize(frame.size() + 2);
        putU16(frame, lengthOffset, static_cast<std::uint16_t>(packet.size()));
        frame.insert(frame.end(), packet.begin(), packet.end());
    }
    return frame;
}

struct Collector {
    int count = 0;
    TickPacket first;
    TickPacket second;
};

bool collect(void* context, const TickPacket& packet) {
    auto* collector = static_cast<Collector*>(context);
    if (collector->count == 0) collector->first = packet;
    if (collector->count == 1) collector->second = packet;
    ++collector->count;
    return true;
}

void testSegments() {
    CHECK(parseSegment("NSE") == Segment::Nse);
    CHECK(parseSegment("NSE_EQ") == Segment::Nse);
    CHECK(parseSegment("NSE_FNO") == Segment::Nfo);
    CHECK(parseSegment("NFO-OPT") == Segment::Nfo);
    CHECK(parseSegment("BSE_CURRENCY") == Segment::Bcd);
    CHECK(parseSegment("MCX") == Segment::Mcx);
    CHECK(parseSegment("INDICES") == Segment::Indices);
    CHECK(!parseSegment("UNKNOWN"));
    CHECK(canonicalExchange("NSE_FNO") == "NFO");
    CHECK(canonicalExchange("nse") == "NSE");
    CHECK(segmentFromToken(0x00000009u) == Segment::Indices);
    CHECK(segmentFromToken(0x00010002u) == Segment::Nfo);
    CHECK(std::fabs(priceDivisor(0x00000003u) - 10'000'000.0) < 1e-9);
    CHECK(std::fabs(priceDivisor(0x00000007u) - 100.0) < 1e-9);
    CHECK(isDerivativeSegment("NFO"));
    CHECK(isDerivativeSegment("BSE_FNO"));
    CHECK(!isDerivativeSegment("NSE"));
}

void testLtpAndFullPackets() {
    const auto ltp = ltpPacket(0x00010002u, 4'084'00);
    TickPacket packet;
    CHECK(decodePacket(ltp, packet));
    CHECK(packet.mode == PacketMode::Ltp);
    CHECK(packet.token == 0x00010002u);
    CHECK(packet.segment == Segment::Nfo);
    CHECK(packet.hasLtp);
    CHECK(std::fabs(packet.ltp - 4'084.0) < 1e-6);

    std::array<DepthEntry, 10> depth{};
    for (std::size_t i = 0; i < 5; ++i) {
        depth[i] = {11u + static_cast<std::uint32_t>(i),
                    12'340u - static_cast<std::uint32_t>(i) * 10u,
                    static_cast<std::uint16_t>(3 + i)};
        depth[5 + i] = {22u + static_cast<std::uint32_t>(i),
                        12'350u + static_cast<std::uint32_t>(i) * 10u,
                        static_cast<std::uint16_t>(4 + i)};
    }
    const auto full = fullPacket(0x00010002u, depth);
    CHECK(decodePacket(full, packet));
    CHECK(packet.mode == PacketMode::Full);
    CHECK(packet.index == false);
    CHECK(std::fabs(packet.ltp - 123.45) < 1e-6);
    CHECK(std::fabs(packet.lastQuantity - 7.0) < 1e-9);
    CHECK(std::fabs(packet.averagePrice - 123.0) < 1e-9);
    CHECK(std::fabs(packet.volume - 100'000.0) < 1e-9);
    CHECK(std::fabs(packet.totalBuyQuantity - 5'000.0) < 1e-9);
    CHECK(std::fabs(packet.totalSellQuantity - 6'000.0) < 1e-9);
    CHECK(std::fabs(packet.open - 120.0) < 1e-9);
    CHECK(std::fabs(packet.high - 125.0) < 1e-9);
    CHECK(std::fabs(packet.low - 119.0) < 1e-9);
    CHECK(std::fabs(packet.previousClose - 121.0) < 1e-9);
    CHECK(packet.timestampNs == 1'700'000'005ll * 1'000'000'000ll);
    CHECK(std::fabs(packet.openInterest - 42.0) < 1e-9);
    CHECK(packet.depthLevels == kMaxDepthLevels);
    CHECK(std::fabs(packet.depth[0].bidPrice - 123.4) < 1e-6);
    CHECK(std::fabs(packet.depth[0].bidSize - 11.0) < 1e-9);
    CHECK(packet.depth[0].bidOrders == 3);
    CHECK(std::fabs(packet.depth[0].askPrice - 123.5) < 1e-6);
    CHECK(std::fabs(packet.depth[0].askSize - 22.0) < 1e-9);
    CHECK(packet.depth[0].askOrders == 4);

    // Unknown packet lengths decode as Unknown instead of failing the frame.
    std::vector<std::byte> odd(12);
    putU32(odd, 0, 0x00010002u);
    CHECK(decodePacket(odd, packet));
    CHECK(packet.mode == PacketMode::Unknown);
}

void testIndexPacketAndFrame() {
    const auto index = indexFullPacket(256'265u, 1'700'000'010u); // low byte 9
    TickPacket packet;
    CHECK(decodePacket(index, packet));
    CHECK(packet.mode == PacketMode::IndexFull);
    CHECK(packet.index);
    CHECK(packet.segment == Segment::Indices);
    CHECK(std::fabs(packet.ltp - 200.0) < 1e-9);
    CHECK(std::fabs(packet.high - 205.0) < 1e-9);
    CHECK(std::fabs(packet.low - 190.0) < 1e-9);
    CHECK(std::fabs(packet.open - 195.0) < 1e-9);
    CHECK(std::fabs(packet.previousClose - 192.0) < 1e-9);
    CHECK(packet.timestampNs == 1'700'000'010ll * 1'000'000'000ll);

    std::array<DepthEntry, 10> depth{};
    for (auto& entry : depth) entry = {1u, 100u, 1u};
    const auto frame = frameOf({ltpPacket(0x00010002u, 12'345),
                                fullPacket(0x00010002u, depth),
                                index});
    Collector collector;
    CHECK(decodeMessage(frame, collect, &collector));
    CHECK(collector.count == 3);
    CHECK(collector.second.mode == PacketMode::Full);
}

void testDepthNormalization() {
    std::array<DepthEntry, 10> depth{};
    for (std::size_t i = 0; i < 5; ++i) {
        depth[i] = {static_cast<std::uint32_t>(10 + i),
                    static_cast<std::uint32_t>(12'340 - i * 10), 3u};
        depth[5 + i] = {static_cast<std::uint32_t>(20 + i),
                        static_cast<std::uint32_t>(12'350 + i * 10), 4u};
    }
    TickPacket packet;
    CHECK(decodePacket(fullPacket(0x00010002u, depth), packet));

    vc::brokers::common::DepthBook book;
    book.reserve(kMaxDepthLevels, kMaxDepthLevels);
    applyDepth(book, packet);
    CHECK(book.bidLevels() == kMaxDepthLevels);
    CHECK(book.askLevels() == kMaxDepthLevels);
    CHECK(std::fabs(book.bids().front().price - 123.4) < 1e-6);
    CHECK(std::fabs(book.asks().front().price - 123.5) < 1e-6);
    CHECK(book.bids().front().orders == 3);
    CHECK(book.asks().front().orders == 4);
}

void testControlFrames() {
    const std::array<std::uint32_t, 2> tokens{{738'561u, 408'065u}};
    CHECK(subscribeMessage(tokens, true) ==
          "{\"a\":\"subscribe\",\"v\":[738561,408065]}");
    CHECK(subscribeMessage(tokens, false) ==
          "{\"a\":\"unsubscribe\",\"v\":[738561,408065]}");
    CHECK(modeMessage("full", tokens) ==
          "{\"a\":\"mode\",\"v\":[\"full\",[738561,408065]]}");
    CHECK(urlEncode("NSE:REL IANCE") == "NSE%3AREL%20IANCE");
}

void testDatesAndResolutions() {
    const std::int64_t midnight = parseDateToNs("2024-01-01");
    CHECK(midnight == 1'704'067'200ll * 1'000'000'000ll);
    CHECK(formatDateUtc(midnight) == "2024-01-01");
    const std::int64_t ist0915 =
        midnight + (3 * 3'600ll + 45 * 60ll) * 1'000'000'000ll; // 09:15 IST
    CHECK(formatDateTimeIst(ist0915) == "2024-01-01 09:15:00");
    CHECK(parseDateTimeIst("2024-01-01 09:15:00") == ist0915);
    CHECK(parseIsoTimestamp("2024-01-01T09:15:00+0530") == ist0915);
    CHECK(parseIsoTimestamp("2024-01-01T03:45:00Z") == ist0915);
    CHECK(parseDateToNs("2026-02-31") == 0);
    CHECK(parseDateToNs("not-a-date") == 0);
    CHECK(parseDateTimeIst("") == 0);

    CHECK(!chooseResolution(30));
    const auto minute = chooseResolution(60);
    CHECK(minute && minute->intervalName == "minute" && minute->native);
    CHECK(minute->maxDaysPerRequest == 59);
    const auto ninety = chooseResolution(90);
    CHECK(ninety && ninety->intervalName == "minute" && !ninety->native);
    CHECK(ninety->sourceSeconds == 60 && ninety->requestedSeconds == 90);
    const auto three = chooseResolution(180);
    CHECK(three && three->intervalName == "3minute" && three->native);
    const auto hour = chooseResolution(3'600);
    CHECK(hour && hour->intervalName == "60minute" && hour->native);
    const auto day = chooseResolution(86'400);
    CHECK(day && day->intervalName == "day" && !day->intraday && day->native);
}

void testInstrumentCsv() {
    const std::string csv =
        "instrument_token,exchange_token,tradingsymbol,name,last_price,expiry,"
        "strike,tick_size,lot_size,instrument_type,segment,exchange\n"
        "256265,260105,NIFTY 50,NIFTY 50,0,,,0,0,,INDICES,NSE\n"
        "738561,177665,RELIANCE,Reliance Industries,2900,,,5,1,EQ,NSE,NSE\n"
        "12345,12345,NIFTY24JAN25000CE,NIFTY,100,2024-01-25,25000,5,50,CE,"
        "NFO-OPT,NFO\n"
        "23456,23456,NIFTY24JANFUT,NIFTY,200,2024-01-25,0,5,50,FUT,NFO-FUT,NFO\n"
        "bad,row,SKIP\n";

    std::vector<InstrumentRecord> records;
    CHECK(parseInstrumentCsv(csv, records));
    CHECK(records.size() == 4);
    if (records.size() == 4) {
        const auto& index = records[0];
        CHECK(index.isIndex);
        CHECK(index.instrument.symbol == "NIFTY 50");
        CHECK(index.instrument.exchange == "NSE");
        CHECK(index.instrument.supportsOptions);
        CHECK(index.instrument.isIndex);
        CHECK(index.underlyingCode == "NIFTY");
        CHECK(index.instrumentType == "INDEX");

        const auto& equity = records[1];
        CHECK(!equity.isIndex && !equity.isOption && !equity.isFuture);
        CHECK(equity.instrument.symbol == "RELIANCE");
        CHECK(std::fabs(equity.instrument.contractMultiplier - 1.0) < 1e-9);

        const auto& option = records[2];
        CHECK(option.isOption);
        CHECK(option.right == vc::OptionRight::Call);
        CHECK(std::fabs(option.strike - 25'000.0) < 1e-9);
        CHECK(option.expiryNs == parseDateToNs("2024-01-25"));
        CHECK(option.underlyingCode == "NIFTY");
        CHECK(std::fabs(option.instrument.contractMultiplier - 50.0) < 1e-9);

        const auto& future = records[3];
        CHECK(future.isFuture);
        CHECK(future.underlyingCode == "NIFTY");
    }

    CHECK(underlyingCode("NIFTY 50") == "NIFTY");
    CHECK(underlyingCode("NIFTY BANK") == "BANKNIFTY");
    CHECK(underlyingCode("NSE:RELIANCE-EQ") == "RELIANCE");
    CHECK(formatStrikeCompact(25'000.0) == "25000");
    CHECK(formatStrikeCompact(25'000.50) == "25000.5");
}

void testChecksum() {
    CHECK(sha256Hex("abc") ==
          "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(sha256Hex("") ==
          "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
}

} // namespace

int main() {
    testSegments();
    testLtpAndFullPackets();
    testIndexPacketAndFrame();
    testDepthNormalization();
    testControlFrames();
    testDatesAndResolutions();
    testInstrumentCsv();
    testChecksum();

    if (g_failures == 0) {
        std::printf("zerodha_protocol: all checks passed\n");
        return 0;
    }
    std::printf("zerodha_protocol: %d check(s) failed\n", g_failures);
    return 1;
}
