// Self-contained protocol tests (no network, no framework). Returns non-zero on failure.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "AngelOneProtocol.h"

using namespace vc::brokers::angelone;

static int g_failures = 0;
#define CHECK(cond) do { if(!(cond)) { ++g_failures; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while(0)

static void putLe(std::vector<std::byte>& b, size_t off, uint64_t v, int n) {
    for (int i = 0; i < n; i++) b[off + i] = std::byte((v >> (8 * i)) & 0xff);
}

int main() {
    // ---- timestamps ----
    auto a = parseTimestampNs("2021-02-08T09:15:00+05:30");
    CHECK(a.has_value());
    auto b = parseTimestampNs("2021-02-08 09:15:00", kIstOffsetMinutes);
    CHECK(a == b);
    CHECK(parseTimestampNs("1970-01-01T00:00:00Z").value_or(-1) == 0);
    CHECK(parseTimestampNs("2021-02-08T09:15:00+0530").value_or(-1) == *a);
    CHECK(parseTimestampNs("garbage").has_value() == false);
    CHECK(msToNs(1700000000000LL) == 1700000000000LL * 1000000LL);
    CHECK(formatIstDateTime(*a) == "2021-02-08 09:15");
    CHECK(formatUtcIso(*a) == "2021-02-08T03:45:00Z");
    // round trip civil
    int y; unsigned m, d;
    civilFromDays(18666, y, m, d); CHECK(y == 2021 && m == 2 && d == 8);
    CHECK(daysFromCivil(2021, 2, 8) == 18666);
    // epoch second for a known date 2021-02-08 03:45 UTC == 1612755900
    CHECK(*a == 1612755900LL * kNsPerSecond);

    // ---- expiry ----
    auto e1 = parseExpiryNs("25JAN2024");
    CHECK(e1.has_value());
    CHECK(formatExpiryAngelOne(*e1) == "25JAN2024");
    CHECK(formatExpiryShort(*e1) == "25JAN24");
    CHECK(parseExpiryNs("25JAN24").value_or(0) == *e1); // 2-digit year
    CHECK(parseExpiryNs("2024-01-25").value_or(0) == *e1); // ISO
    // 15:30 IST == 10:00 UTC
    CHECK(*e1 % (86400LL * kNsPerSecond) == 10LL * 3600 * kNsPerSecond);

    // ---- bucketStart ----
    CHECK(bucketStartNs(123456789, 1000000000LL) == 0);
    CHECK(bucketStartNs(1500000000LL, 1000000000LL) == 1000000000LL);
    CHECK(bucketStartNs(-500LL, 1000LL) == -1000LL);

    // ---- intervals ----
    CHECK(chooseCandleInterval(60)->interval.name == std::string("ONE_MINUTE"));
    CHECK(chooseCandleInterval(86400)->interval.name == std::string("ONE_DAY"));
    CHECK(!chooseCandleInterval(30).has_value());
    auto twoMin = chooseCandleInterval(120);
    CHECK(twoMin.has_value() && !twoMin->native && twoMin->interval.seconds == 60);
    auto oneWeek = chooseCandleInterval(604800);
    CHECK(oneWeek.has_value() && !oneWeek->native && oneWeek->interval.seconds == 86400);

    // ---- exchange mapping ----
    CHECK(exchangeInfo("NSE").webSocketType == 1);
    CHECK(exchangeInfo("NFO").webSocketType == 2);
    CHECK(exchangeInfo("NSE_FO").webSocketType == 2);
    CHECK(exchangeInfo("BSE").webSocketType == 3);
    CHECK(exchangeInfo("BFO").webSocketType == 4);
    CHECK(exchangeInfo("MCX").webSocketType == 5);
    CHECK(exchangeInfo("NCX").webSocketType == 7);
    CHECK(exchangeInfo("CDE").webSocketType == 13);
    CHECK(exchangeInfo("").webSocketType == 1);
    CHECK(priceScaleForExchangeType(1) == 100.0);
    CHECK(priceScaleForExchangeType(7) == 10000000.0);
    CHECK(priceScaleForExchangeType(13) == 10000000.0);

    // ---- option symbol ----
    auto o = parseOptionSymbol("BANKNIFTY25JAN2769800CE");
    CHECK(o.isOption);
    CHECK(o.right == vc::OptionRight::Call);
    CHECK(o.strike == 69800.0);
    CHECK(o.underlying == "BANKNIFTY");
    CHECK(o.expiryRaw == "25JAN27");
    CHECK(o.expiryNs.has_value());
    auto p = parseOptionSymbol("NIFTY28NOV2424500PE");
    CHECK(p.isOption && p.right == vc::OptionRight::Put && p.strike == 24500.0 && p.underlying == "NIFTY");
    CHECK(!parseOptionSymbol("RELIANCE-EQ").isOption);
    CHECK(isOptionInstrumentType("OPTIDX"));
    CHECK(isOptionInstrumentType("OPTSTK"));
    CHECK(!isOptionInstrumentType("EQ"));

    // ---- mode-3 packet ----
    std::vector<std::byte> pkt(379, std::byte{0});
    pkt[0] = std::byte(3); pkt[1] = std::byte(1);
    const char* tok = "26000"; std::memcpy(pkt.data() + 2, tok, 5);
    putLe(pkt, 27, 123456, 8);
    putLe(pkt, 35, 1700000000000ULL, 8);
    putLe(pkt, 43, 2456789, 8);   // paise -> 24567.89
    putLe(pkt, 51, 10, 8);
    putLe(pkt, 59, 2450000, 8);
    putLe(pkt, 67, 100000, 8);
    double tb = 50000.0, ts = 40000.0; uint64_t tbb, tsb;
    std::memcpy(&tbb, &tb, 8); std::memcpy(&tsb, &ts, 8);
    putLe(pkt, 75, tbb, 8); putLe(pkt, 83, tsb, 8);
    putLe(pkt, 91, 2400000, 8); putLe(pkt, 99, 2500000, 8); putLe(pkt, 107, 2400000, 8); putLe(pkt, 115, 2440000, 8);
    putLe(pkt, 123, 1700000001000ULL, 8);
    putLe(pkt, 131, 99999, 8);
    for (int i = 0; i < 10; i++) {
        size_t off = 147 + (size_t)i * 20; int flag = i < 5 ? 1 : 0; putLe(pkt, off, (uint64_t)flag, 2);
        putLe(pkt, off + 2, 100 + i, 8); putLe(pkt, off + 10, (uint64_t)(i < 5 ? 2450000 : 2460000), 8); putLe(pkt, off + 18, 3, 2);
    }
    putLe(pkt, 347, 2600000, 8); putLe(pkt, 355, 2300000, 8); putLe(pkt, 363, 2500000, 8); putLe(pkt, 371, 2400000, 8);

    LivePacket lp;
    CHECK(parseLivePacket(std::span<const std::byte>(pkt.data(), pkt.size()), lp));
    CHECK(lp.subscriptionMode == 3 && lp.exchangeType == 1);
    CHECK(lp.token == "26000");
    CHECK(lp.sequenceNumber == 123456);
    CHECK(lp.exchangeTimestampMs == 1700000000000LL);
    CHECK(lp.lastTradedPrice == 24567.89);
    CHECK(lp.lastTradedQuantity == 10);
    CHECK(lp.volumeTradedToday == 100000);
    CHECK(lp.openInterest == 99999 && lp.hasOpenInterest);
    CHECK(lp.bestBidCount == 5 && lp.bestAskCount == 5);
    std::vector<vc::MarketDepthLevel> depth; bestFiveToDepth(lp, depth);
    CHECK(depth.size() == 10);
    CHECK(depth[0].bidSize == 100.0 && depth[0].askSize == 0.0);   // bid {p,size,0}
    CHECK(depth[5].askSize == 105.0 && depth[5].bidSize == 0.0);   // ask {p,0,size}
    CHECK(depth[0].bidOrders == 3 && depth[5].askOrders == 3);     // counts preserved
    // short packet rejected
    CHECK(!parseLivePacket(std::span<const std::byte>(pkt.data(), 10), lp));

    // ---- depth-20 packet (mode 4, 443 bytes) ----
    auto buildDepth20 = [](int realLevels) {
        std::vector<std::byte> packet(443, std::byte{0});
        packet[0] = std::byte(4); packet[1] = std::byte(1);
        std::memcpy(packet.data() + 2, "26000", 5);
        putLe(packet, 27, 1, 8); putLe(packet, 35, 1700000000000ULL, 8);
        for (int i = 0; i < realLevels; ++i) {
            const size_t b = 43 + static_cast<size_t>(i) * 10;
            putLe(packet, b, static_cast<uint64_t>(10 + i), 4);
            putLe(packet, b + 4, static_cast<uint64_t>(2450000 - i * 100), 4);
            putLe(packet, b + 8, static_cast<uint64_t>(i + 1), 2);
            const size_t a = 43 + 200 + static_cast<size_t>(i) * 10;
            putLe(packet, a, static_cast<uint64_t>(20 + i), 4);
            putLe(packet, a + 4, static_cast<uint64_t>(2460000 + i * 100), 4);
            putLe(packet, a + 8, static_cast<uint64_t>(50 + i), 2);
        }
        return packet;
    };

    std::vector<vc::MarketDepthLevel> d20(60);
    const auto full = buildDepth20(20);
    const std::size_t fullCount = parseDepth20Packet(
        std::span<const std::byte>(full.data(), full.size()),
        std::span<vc::MarketDepthLevel>(d20.data(), d20.size()));
    CHECK(fullCount == 40);
    CHECK(d20[0].price == 24500.0 && d20[0].bidSize == 10.0 && d20[0].bidOrders == 1);
    CHECK(d20[19].bidOrders == 20 && d20[19].askSize == 0.0);
    CHECK(d20[20].price == 24600.0 && d20[20].askSize == 20.0 && d20[20].askOrders == 50);
    CHECK(d20[39].askOrders == 69 && d20[39].bidSize == 0.0);

    // Variable depth: only five real levels per side, the rest are empty
    // provider slots. They must not be padded into the result.
    std::fill(d20.begin(), d20.end(), vc::MarketDepthLevel{});
    const auto partial = buildDepth20(5);
    const std::size_t partialCount = parseDepth20Packet(
        std::span<const std::byte>(partial.data(), partial.size()),
        std::span<vc::MarketDepthLevel>(d20.data(), d20.size()));
    CHECK(partialCount == 10);
    CHECK(d20[4].bidSize == 14.0);
    CHECK(d20[5].askSize == 20.0 && d20[9].askOrders == 54);
    // malformed depth packet rejected
    CHECK(parseDepth20Packet(std::span<const std::byte>(full.data(), 42), 
                             std::span<vc::MarketDepthLevel>(d20.data(), d20.size())) == 0);

    // ---- LTP packet (51 bytes) ----
    std::vector<std::byte> ltp(51, std::byte{0});
    ltp[0] = std::byte(1); ltp[1] = std::byte(1); std::memcpy(ltp.data() + 2, "9999", 4);
    putLe(ltp, 27, 7, 8); putLe(ltp, 35, 1700000000000ULL, 8); putLe(ltp, 43, 100000, 8);
    LivePacket lp1;
    CHECK(parseLivePacket(std::span<const std::byte>(ltp.data(), ltp.size()), lp1));
    CHECK(lp1.lastTradedPrice == 1000.0 && !lp1.hasLastTradedQuantity);
    CHECK(lp1.sequenceNumber == 7);

    if (g_failures == 0) { std::printf("ALL PROTOCOL TESTS PASSED\n"); return 0; }
    std::printf("%d failures\n", g_failures); return 1;
}
