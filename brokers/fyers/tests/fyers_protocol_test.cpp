#include "FyersProtocol.h"

#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace {

using namespace vc::brokers::fyers;

void appendVarint(std::vector<std::byte>& out, std::uint64_t value) {
    do {
        std::uint8_t byte = static_cast<std::uint8_t>(value & 0x7fu);
        value >>= 7u;
        if (value != 0) byte |= 0x80u;
        out.push_back(static_cast<std::byte>(byte));
    } while (value != 0);
}

void appendTag(std::vector<std::byte>& out, std::uint32_t field, std::uint32_t wire) {
    appendVarint(out, (static_cast<std::uint64_t>(field) << 3u) | wire);
}

void appendBytes(std::vector<std::byte>& out, std::uint32_t field,
                 const std::vector<std::byte>& payload) {
    appendTag(out, field, 2);
    appendVarint(out, payload.size());
    out.insert(out.end(), payload.begin(), payload.end());
}

void appendString(std::vector<std::byte>& out, std::uint32_t field, std::string_view text) {
    appendTag(out, field, 2);
    appendVarint(out, text.size());
    for (char ch : text) out.push_back(static_cast<std::byte>(ch));
}

void appendWrapperUInt64(std::vector<std::byte>& out, std::uint32_t field, std::uint64_t value) {
    std::vector<std::byte> inner;
    if (value != 0) {
        appendTag(inner, 1, 0);
        appendVarint(inner, value);
    }
    appendBytes(out, field, inner);
}

void appendWrapperInt64(std::vector<std::byte>& out, std::uint32_t field, std::int64_t value) {
    appendWrapperUInt64(out, field, static_cast<std::uint64_t>(value));
}

std::vector<std::byte> encodeMarketLevel(std::uint32_t index,
                                         std::optional<std::int64_t> pricePaise,
                                         std::optional<std::uint32_t> size,
                                         std::optional<std::uint32_t> orders) {
    std::vector<std::byte> level;
    if (pricePaise) appendWrapperInt64(level, 1, *pricePaise);
    if (size) appendWrapperUInt64(level, 2, *size);
    if (orders) appendWrapperUInt64(level, 3, *orders);
    appendWrapperUInt64(level, 4, index);
    return level;
}

std::vector<std::byte> encode50DepthSnapshot() {
    std::vector<std::byte> depth;
    appendWrapperUInt64(depth, 1, 123456);
    appendWrapperUInt64(depth, 2, 654321);
    for (std::uint32_t i = 0; i < 50; ++i) {
        // Asks: ascending from 750.05 to 752.50 (in paise)
        appendBytes(depth, 3, encodeMarketLevel(i, 75005 + static_cast<std::int64_t>(i) * 5,
                                                100 + i, 2 + (i % 5)));
        // Bids: descending from 750.00 to 747.55 (in paise)
        appendBytes(depth, 4, encodeMarketLevel(i, 75000 - static_cast<std::int64_t>(i) * 5,
                                                200 + i, 3 + (i % 7)));
    }

    std::vector<std::byte> quote;
    appendWrapperInt64(quote, 1, 75000);       // ltp 750.00
    appendWrapperUInt64(quote, 2, 1700000000); // ltt
    appendWrapperUInt64(quote, 3, 25);         // ltq
    appendWrapperUInt64(quote, 4, 987654);     // volume

    std::vector<std::byte> feed;
    appendBytes(feed, 1, quote);
    appendBytes(feed, 4, depth);
    appendWrapperUInt64(feed, 6, 1700000000);
    appendString(feed, 11, "NSE:SBIN-EQ");
    appendTag(feed, 9, 0);
    appendVarint(feed, 42);
    appendTag(feed, 10, 0);
    appendVarint(feed, 1); // snapshot = true

    std::vector<std::byte> mapEntry;
    appendString(mapEntry, 1, "NSE:SBIN-EQ");
    appendBytes(mapEntry, 2, feed);

    std::vector<std::byte> msg;
    appendTag(msg, 1, 0);
    appendVarint(msg, 1); // type
    appendBytes(msg, 2, mapEntry);
    appendTag(msg, 3, 0);
    appendVarint(msg, 1); // snapshot = true
    return msg;
}

std::vector<std::byte> encodePartialDiff() {
    std::vector<std::byte> depth;
    // Update bid level 0 quantity only, and clear bid level 1 (size = 0)
    appendBytes(depth, 4, encodeMarketLevel(0, std::nullopt, 999, std::nullopt));
    appendBytes(depth, 4, encodeMarketLevel(1, std::nullopt, 0, std::nullopt));

    std::vector<std::byte> feed;
    appendBytes(feed, 4, depth);
    appendString(feed, 11, "NSE:SBIN-EQ");

    std::vector<std::byte> mapEntry;
    appendString(mapEntry, 1, "NSE:SBIN-EQ");
    appendBytes(mapEntry, 2, feed);

    std::vector<std::byte> msg;
    appendTag(msg, 1, 0);
    appendVarint(msg, 1);
    appendBytes(msg, 2, mapEntry);
    return msg;
}

} // namespace

int main() {
    using namespace vc::brokers::fyers;

    // 1. Decode 50-depth protobuf snapshot + quote
    const auto snapshotBytes = encode50DepthSnapshot();
    struct State {
        bool called = false;
        vc::brokers::common::DepthBook book;
    } state;
    state.book.reserve(kMaxDepthLevels, kMaxDepthLevels);

    SocketMessageInfo info;
    const bool ok = decodeSocketMessage(
        snapshotBytes,
        [](void* ctx, const Feed& feed, bool snapshot) -> bool {
            auto* s = static_cast<State*>(ctx);
            s->called = true;
            assert(snapshot);
            assert(feed.ticker == "NSE:SBIN-EQ");
            assert(feed.hasQuote);
            assert(feed.quote.hasLastTradedPrice);
            assert(std::abs(paiseToRupees(feed.quote.lastTradedPricePaise) - 750.0) < 1e-9);
            assert(feed.quote.lastTradedQuantity == 25);
            assert(feed.hasDepth);
            assert(feed.depth.bidCount == 50);
            assert(feed.depth.askCount == 50);
            applyDepthUpdate(s->book, feed.depth, snapshot);
            return true;
        },
        &state, info);
    assert(ok);
    assert(state.called);
    assert(info.feedCount == 1);
    assert(state.book.bidLevels() == 50);
    assert(state.book.askLevels() == 50);
    assert(std::abs(state.book.bids().front().price - 750.00) < 1e-9);
    assert(std::abs(state.book.bids().front().size - 200.0) < 1e-9);
    assert(std::abs(state.book.asks().front().price - 750.05) < 1e-9);

    // 2. Apply partial diff (update bid slot 0 size, clear bid slot 1)
    const auto diffBytes = encodePartialDiff();
    const bool diffOk = decodeSocketMessage(
        diffBytes,
        [](void* ctx, const Feed& feed, bool snapshot) -> bool {
            auto* s = static_cast<State*>(ctx);
            assert(!snapshot);
            applyDepthUpdate(s->book, feed.depth, snapshot);
            return true;
        },
        &state, info);
    assert(diffOk);
    assert(state.book.bidLevels() == 49);
    assert(std::abs(state.book.bids().front().size - 999.0) < 1e-9);
    assert(std::abs(state.book.bids().front().price - 750.00) < 1e-9);

    // 3. Symbol & resolution helpers
    assert(fyersTicker("SBIN-EQ", "NSE") == "NSE:SBIN-EQ");
    assert(fyersTicker("NSE:RELIANCE-EQ", "NSE") == "NSE:RELIANCE-EQ");
    assert(underlyingCode("NSE:NIFTY50-INDEX") == "NIFTY");
    const auto res = chooseResolution(60);
    assert(res.has_value() && res->native);

    // 4. Control frame
    const std::string sub = subscribeMessage("NSE:SBIN-EQ", "1", true, "depth");
    assert(sub.find("\"mode\":\"depth\"") != std::string::npos);
    assert(sub.find("\"NSE:SBIN-EQ\"") != std::string::npos);
    constexpr std::string_view depthChannel = "1";
    const std::string resume = resumeChannelsMessage(
        std::span<const std::string_view>(&depthChannel, 1));
    assert(resume == "{\"type\":2,\"data\":{\"resumeChannels\":[\"1\"],\"pauseChannels\":[]}}");

    return 0;
}
