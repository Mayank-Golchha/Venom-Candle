// Self-contained tests for the shared broker infrastructure (no network, no
// framework). Returns non-zero on failure.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "brokers/BrokerCapabilities.h"
#include "brokers/common/DepthBook.h"
#include "brokers/common/HistoryUtils.h"
#include "brokers/common/JsonHelpers.h"
#include "brokers/common/RateLimiter.h"
#include "brokers/common/SubscriptionRegistry.h"
#include "brokers/common/Totp.h"
#include "nlohmann/json.hpp"

using namespace vc::brokers;
using namespace vc::brokers::common;

static int g_failures = 0;
#define CHECK(cond) do { if(!(cond)) { ++g_failures; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while(0)

namespace {

std::vector<vc::MarketDepthLevel> makeBook(std::size_t levelsPerSide) {
    std::vector<vc::MarketDepthLevel> rows;
    rows.reserve(levelsPerSide * 2);
    for (std::size_t i = 0; i < levelsPerSide; ++i) {
        vc::MarketDepthLevel bid;
        bid.price = 100.0 - static_cast<double>(i);
        bid.bidSize = 10.0 + static_cast<double>(i);
        bid.bidOrders = static_cast<std::int32_t>(5 + i);
        rows.push_back(bid);
    }
    for (std::size_t i = 0; i < levelsPerSide; ++i) {
        vc::MarketDepthLevel ask;
        ask.price = 101.0 + static_cast<double>(i);
        ask.askSize = 20.0 + static_cast<double>(i);
        ask.askOrders = static_cast<std::int32_t>(7 + i);
        rows.push_back(ask);
    }
    return rows;
}

void testDepthVariableSizes() {
    for (const std::size_t levels : {5u, 20u, 50u}) {
        DepthBook book(levels, levels);
        const auto rows = makeBook(levels);
        book.replace(rows);
        CHECK(book.bidLevels() == levels);
        CHECK(book.askLevels() == levels);
        CHECK(book.levels().size() == levels * 2);
        // Best-first ordering and real order counts are preserved.
        CHECK(book.bids()[0].price == 100.0);
        CHECK(book.bids()[levels - 1].price == 101.0 - static_cast<double>(levels));
        CHECK(book.asks()[0].price == 101.0);
        CHECK(book.asks()[levels - 1].price == 101.0 + static_cast<double>(levels - 1));
        CHECK(book.bids()[0].orders == 5);
        CHECK(book.asks()[0].orders == 7);
        CHECK(book.levels()[0].bidOrders == 5);
        CHECK(book.levels()[levels].askOrders == 7);
    }
}

void testDepthNoPaddingAndMissingFields() {
    DepthBook book(20, 20);
    std::vector<vc::MarketDepthLevel> rows;
    // Only three real levels per side; the remaining SNAP_QUOTE slots are
    // reported by the provider as zero and must not appear.
    for (int i = 0; i < 3; ++i) {
        vc::MarketDepthLevel bid;
        bid.price = 50.0 - i;
        bid.bidSize = 1.0 + i;
        rows.push_back(bid);
        vc::MarketDepthLevel ask;
        ask.price = 51.0 + i;
        ask.askSize = 2.0 + i;
        rows.push_back(ask);
    }
    // 37 zero-quantity placeholders (as a 20-level enabled feed can send).
    for (int i = 0; i < 37; ++i) rows.push_back(vc::MarketDepthLevel{});
    book.replace(rows);
    CHECK(book.bidLevels() == 3);
    CHECK(book.askLevels() == 3);
    CHECK(book.levels().size() == 6);
    // Providers that omit order counts leave -1 (unknown), not zero.
    CHECK(book.levels()[0].bidOrders == -1);
    CHECK(book.levels()[3].askOrders == -1);
}

void testDepthPartialUpdates() {
    DepthBook book(20, 20);
    std::vector<DepthBook::Level> bids;
    for (int i = 0; i < 20; ++i) bids.push_back({100.0 - i, 10.0 + i, 1 + i});
    book.replaceSide(DepthBook::Side::Bid, bids);
    CHECK(book.bidLevels() == 20);
    CHECK(book.bids()[2].size == 12.0);

    // Update slots 2..3 (same prices, new size/count).
    const std::vector<DepthBook::Level> update = {{98.0, 55.0, 9}, {97.0, 66.0, 10}};
    book.applyPartial(DepthBook::Side::Bid, 2, update);
    CHECK(book.bids()[2].size == 55.0);
    CHECK(book.bids()[2].orders == 9);
    CHECK(book.bids()[3].size == 66.0);

    // Clearing a slot removes only that level; later slots stay addressable.
    const std::vector<DepthBook::Level> clear = {{0.0, 0.0, -1}};
    book.applyPartial(DepthBook::Side::Bid, 2, clear);
    CHECK(book.bidLevels() == 19);
    CHECK(book.bids()[2].size == 66.0); // old slot 3 moved up in the published view

    // A later partial update still addresses provider slot 4, not published index 4.
    const std::vector<DepthBook::Level> later = {{96.0, 77.0, 11}};
    book.applyPartial(DepthBook::Side::Bid, 4, later);
    CHECK(book.bidLevels() == 19);
    const auto found = std::find_if(book.bids().begin(), book.bids().end(),
        [](const DepthBook::Level& level) { return level.price == 96.0; });
    CHECK(found != book.bids().end() && found->size == 77.0);
}

void testChartDepthMerging() {
    vc::MarketDepthBook chartBook;
    const vc::MarketDepthLevel first{100.0, 5.0, 0.0, 3, -1};
    const vc::MarketDepthLevel second{100.0, 7.0, 0.0, 4, -1};
    const vc::MarketDepthLevel rows[] = {first, second};
    chartBook.replace(rows);
    auto view = chartBook.view();
    CHECK(view.levels().size() == 1);
    CHECK(view.levels()[0].bidSize == 12.0);
    CHECK(view.levels()[0].bidOrders == 7); // both counts known -> summed

    const vc::MarketDepthLevel known{100.0, 5.0, 0.0, 3, -1};
    const vc::MarketDepthLevel unknown{100.0, 7.0, 0.0, -1, -1};
    const vc::MarketDepthLevel mixed[] = {known, unknown};
    chartBook.replace(mixed);
    view = chartBook.view();
    CHECK(view.levels().size() == 1);
    CHECK(view.levels()[0].bidOrders == -1); // one unknown -> unknown
    CHECK(view.levels()[0].bidSize == 12.0);
}

void testHistoryHelpers() {
    HistoryChunker chunker(0, 100, 30);
    TimeRange range;
    std::vector<std::pair<std::int64_t, std::int64_t>> got;
    while (chunker.next(range)) got.emplace_back(range.beginNs, range.endNs);
    CHECK(got.size() == 4);
    CHECK(got[0].first == 0 && got[0].second == 30);
    CHECK(got[1].first == 31 && got[1].second == 61);
    CHECK(got[3].first == 93 && got[3].second == 100);
    HistoryChunker empty(100, 50, 30);
    CHECK(!empty.next(range));

    std::vector<vc::Candle> candles(3);
    candles[0].openTime = 0; candles[0].open = 10; candles[0].high = 12; candles[0].low = 9; candles[0].close = 11; candles[0].volume = 1;
    candles[1].openTime = 100; candles[1].open = 11; candles[1].high = 13; candles[1].low = 10; candles[1].close = 12; candles[1].volume = 2;
    candles[2].openTime = 100; candles[2].open = 12; candles[2].high = 14; candles[2].low = 11; candles[2].close = 13; candles[2].volume = 3;
    sortAndDedupeCandles(candles);
    CHECK(candles.size() == 2);
    CHECK(candles[1].close == 13 && candles[1].volume == 3);

    std::vector<vc::Candle> minute(3);
    minute[0].openTime = 0; minute[0].open = 10; minute[0].high = 11; minute[0].low = 9; minute[0].close = 10; minute[0].volume = 1;
    minute[1].openTime = 50; minute[1].open = 10; minute[1].high = 12; minute[1].low = 9; minute[1].close = 11; minute[1].volume = 2;
    minute[2].openTime = 100; minute[2].open = 11; minute[2].high = 13; minute[2].low = 10; minute[2].close = 12; minute[2].volume = 3;
    rebucketCandles(minute, 100);
    CHECK(minute.size() == 2);
    CHECK(minute[0].openTime == 0 && minute[0].high == 12 && minute[0].volume == 3);
    CHECK(minute[1].openTime == 100 && minute[1].volume == 3);

    filterCandlesFrom(minute, 100);
    CHECK(minute.size() == 1 && minute[0].openTime == 100);
}

void testJsonHelpers() {
    const nlohmann::json object = {
        {"number", "12.5"},
        {"integer", "42"},
        {"flag", "true"},
        {"name", 7},
        {"nil", nullptr},
    };
    CHECK(optionalDouble(object, "number").value() == 12.5);
    CHECK(optionalInteger(object, "integer").value() == 42);
    CHECK(!optionalDouble(object, "missing").has_value());
    CHECK(!optionalDouble(object, "nil").has_value());
    CHECK(number(object, "missing", 3.5) == 3.5);
    CHECK(text(object, "name") == "7");
    CHECK(text(object, "missing", "fallback") == "fallback");
    CHECK(boolean(object, "flag"));
    CHECK(!boolean(object, "missing"));
    // Malformed input must not throw out of the helpers.
    const nlohmann::json bad = {{"number", "not-a-number"}};
    CHECK(!optionalDouble(bad, "number").has_value());
    const nlohmann::json array = nlohmann::json::array({1, 2});
    CHECK(!optionalDouble(array, "number").has_value());
}

void testRateLimiterAndSubscriptions() {
    RateLimiter limiter(std::chrono::milliseconds(5));
    CHECK(limiter.acquire());
    CHECK(limiter.acquire()); // waits for the next slot, never fails by itself

    SubscriptionRegistry<int> registry;
    auto first = std::make_shared<int>(1);
    auto second = std::make_shared<int>(2);
    registry.add(10, first);
    registry.add(11, second);
    CHECK(registry.size() == 2);
    CHECK(registry.find(10) == first);
    registry.cancel(10);
    CHECK(registry.cancelled(10));
    int visited = 0;
    registry.forEach([&](const std::shared_ptr<int>&) { ++visited; });
    CHECK(visited == 2);
    CHECK(registry.remove(10) == first);
    CHECK(!registry.find(10));
    CHECK(registry.size() == 1);
    registry.clear();
    CHECK(registry.size() == 0);
}

void testCapabilitiesAndTotp() {
    const BrokerCapabilities none;
    CHECK(!none.hasDepth());
    CHECK(none.maxDepthLevels() == 0);

    BrokerCapabilities caps;
    caps.maxBidDepth = 20;
    caps.maxAskDepth = 20;
    caps.supportsMarketDepth = true;
    caps.supportsVariableDepth = true;
    CHECK(caps.hasDepth());
    CHECK(caps.maxDepthLevels() == 20);

    std::string code;
    std::string error;
    CHECK(!generateTotp("0189", code, error));
    CHECK(!error.empty());
    CHECK(generateTotp("GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ", code, error));
    CHECK(code.size() == 6);
    for (const char ch : code) CHECK(ch >= '0' && ch <= '9');
    std::string secret = "abc";
    wipeSecret(secret);
    CHECK(secret.empty());
}

} // namespace

int main() {
    testDepthVariableSizes();
    testDepthNoPaddingAndMissingFields();
    testDepthPartialUpdates();
    testChartDepthMerging();
    testHistoryHelpers();
    testJsonHelpers();
    testRateLimiterAndSubscriptions();
    testCapabilitiesAndTotp();

    if (g_failures == 0) {
        std::printf("ALL BROKER COMMON TESTS PASSED\n");
        return 0;
    }
    std::printf("%d failures\n", g_failures);
    return 1;
}
