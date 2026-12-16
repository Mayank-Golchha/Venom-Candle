// Reusable variable-depth order book normalizer.
//
// Providers expose different numbers of depth levels (for example 5, 20 or 50)
// and may send either full snapshots or index-based partial updates. This class
// stores the real levels received, never pads to a fixed size and reuses its
// buffers so a steady-state tick does not allocate.
//
// The published view is always best-first and contains only real levels. The
// internal slot arrays keep each provider index stable so a partial update that
// clears a middle slot does not shift later slot numbers.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "data/MarketDepth.h"

namespace vc::brokers::common {

class DepthBook {
public:
    enum class Side : std::uint8_t { Bid, Ask };

    struct Level {
        double price = 0.0;
        double size = 0.0;
        // -1 means the provider did not supply an order count.
        std::int32_t orders = -1;
    };

    // One provider-indexed, field-selective update. `hasPrice`/`hasSize`/
    // `hasOrders` say which fields were present in the wire message; absent
    // fields keep their previous value. This matches feeds (such as Fyers TBT)
    // that send a level number plus only the changed members of that level.
    struct PartialLevel {
        std::size_t index = 0;
        bool hasPrice = false;
        bool hasSize = false;
        bool hasOrders = false;
        double price = 0.0;
        double size = 0.0;
        std::int32_t orders = -1;
    };

    DepthBook() = default;
    DepthBook(std::size_t maxBidLevels, std::size_t maxAskLevels) { reserve(maxBidLevels, maxAskLevels); }

    void reserve(std::size_t maxBidLevels, std::size_t maxAskLevels) {
        m_bidSlots.reserve(maxBidLevels);
        m_askSlots.reserve(maxAskLevels);
        m_bids.reserve(maxBidLevels);
        m_asks.reserve(maxAskLevels);
        m_combined.reserve(maxBidLevels + maxAskLevels);
    }

    void clear() {
        m_bidSlots.clear();
        m_askSlots.clear();
        m_bids.clear();
        m_asks.clear();
        m_combined.clear();
        ++m_revision;
    }

    // Replaces the complete book from combined rows, the same shape used by
    // vc::MarketDepthLevel and the chart callback.
    void replace(std::span<const vc::MarketDepthLevel> levels) {
        m_bids.clear();
        m_asks.clear();
        m_bids.reserve(std::max(m_bids.capacity(), levels.size()));
        m_asks.reserve(std::max(m_asks.capacity(), levels.size()));
        for (const auto& level : levels) {
            if (!std::isfinite(level.price)) continue;
            if (level.bidSize > 0.0) m_bids.push_back({level.price, level.bidSize, level.bidOrders});
            if (level.askSize > 0.0) m_asks.push_back({level.price, level.askSize, level.askOrders});
        }
        normalizeSorted(m_bids, Side::Bid);
        normalizeSorted(m_asks, Side::Ask);
        syncSlotsFromSorted(m_bidSlots, m_bids);
        syncSlotsFromSorted(m_askSlots, m_asks);
        rebuildCombined();
    }

    // Replaces one side from best (index 0) to worst. Missing levels are not
    // invented; zero-size entries are ignored.
    void replaceSide(Side side, std::span<const Level> levels) {
        auto& slots = slotsFor(side);
        slots.assign(levels.begin(), levels.end());
        sanitizeSlots(slots);
        rebuildSide(side);
        rebuildCombined();
    }

    // Applies an index-based partial update. `startIndex` is 0 for the best
    // level. A zero/negative size clears that slot, so missing levels stay
    // missing rather than being padded. Slot indices stay stable across calls.
    void applyPartial(Side side, std::size_t startIndex, std::span<const Level> levels) {
        if (levels.empty()) return;
        auto& slots = slotsFor(side);
        const std::size_t required = startIndex + levels.size();
        if (slots.size() < required) slots.resize(required);
        for (std::size_t i = 0; i < levels.size(); ++i) {
            slots[startIndex + i] = sanitize(levels[i]);
        }
        rebuildSide(side);
        rebuildCombined();
    }

    // Applies provider-indexed, field-selective updates. Level numbers remain
    // stable (index 0 is the provider's best level), and slots that are not
    // mentioned by this packet are left untouched. A zero size hides a level
    // without erasing its last price/order count, so a later quantity-only
    // update can reuse them exactly as the provider intended.
    void applyIndexed(Side side, std::size_t levelCount,
                      std::span<const PartialLevel> updates) {
        auto& slots = slotsFor(side);
        if (slots.size() < levelCount) slots.resize(levelCount);
        bool changed = false;
        for (const auto& update : updates) {
            if (update.index >= levelCount || update.index >= slots.size()) continue;
            auto& slot = slots[update.index];
            if (update.hasPrice) {
                slot.price = std::isfinite(update.price) ? update.price : 0.0;
                changed = true;
            }
            if (update.hasSize) {
                slot.size = (std::isfinite(update.size) && update.size > 0.0)
                    ? update.size : 0.0;
                changed = true;
            }
            if (update.hasOrders) {
                slot.orders = update.orders;
                changed = true;
            }
            if (!std::isfinite(slot.price) || !std::isfinite(slot.size)) {
                slot.price = std::isfinite(slot.price) ? slot.price : 0.0;
                slot.size = 0.0;
            }
        }
        if (!changed) return;
        rebuildSide(side);
        rebuildCombined();
    }

    [[nodiscard]] std::span<const vc::MarketDepthLevel> levels() const noexcept {
        return std::span<const vc::MarketDepthLevel>(m_combined);
    }
    [[nodiscard]] std::span<const Level> bids() const noexcept {
        return std::span<const Level>(m_bids);
    }
    [[nodiscard]] std::span<const Level> asks() const noexcept {
        return std::span<const Level>(m_asks);
    }
    [[nodiscard]] std::size_t bidLevels() const noexcept { return m_bids.size(); }
    [[nodiscard]] std::size_t askLevels() const noexcept { return m_asks.size(); }
    [[nodiscard]] std::uint64_t revision() const noexcept { return m_revision; }

private:
    [[nodiscard]] std::vector<Level>& slotsFor(Side side) noexcept {
        return side == Side::Bid ? m_bidSlots : m_askSlots;
    }
    [[nodiscard]] std::vector<Level>& sortedFor(Side side) noexcept {
        return side == Side::Bid ? m_bids : m_asks;
    }

    static Level sanitize(const Level& level) noexcept {
        if (!std::isfinite(level.price) || !std::isfinite(level.size) || level.size <= 0.0)
            return Level{};
        return level;
    }

    static void sanitizeSlots(std::vector<Level>& slots) {
        for (auto& slot : slots) slot = sanitize(slot);
    }

    static void normalizeSorted(std::vector<Level>& levels, Side side) {
        std::sort(levels.begin(), levels.end(), [side](const Level& a, const Level& b) {
            return side == Side::Bid ? a.price > b.price : a.price < b.price;
        });
        // Merge duplicate price slots; order counts remain unavailable (-1)
        // unless both inputs supplied a count.
        std::size_t out = 0;
        for (const auto& level : levels) {
            if (out > 0 && levels[out - 1].price == level.price) {
                auto& merged = levels[out - 1];
                merged.size += level.size;
                merged.orders = (merged.orders >= 0 && level.orders >= 0)
                    ? merged.orders + level.orders : -1;
            } else {
                levels[out++] = level;
            }
        }
        levels.resize(out);
    }

    static void syncSlotsFromSorted(std::vector<Level>& slots,
                                    const std::vector<Level>& sorted) {
        slots.assign(sorted.begin(), sorted.end());
    }

    void rebuildSide(Side side) {
        auto& sorted = sortedFor(side);
        sorted.clear();
        for (const auto& slot : slotsFor(side)) {
            if (slot.size > 0.0) sorted.push_back(slot);
        }
        normalizeSorted(sorted, side);
    }

    void rebuildCombined() {
        m_combined.clear();
        m_combined.reserve(std::max(m_combined.capacity(), m_bids.size() + m_asks.size()));
        for (const auto& bid : m_bids) {
            vc::MarketDepthLevel row;
            row.price = bid.price;
            row.bidSize = bid.size;
            row.askSize = 0.0;
            row.bidOrders = bid.orders;
            row.askOrders = -1;
            m_combined.push_back(row);
        }
        for (const auto& ask : m_asks) {
            vc::MarketDepthLevel row;
            row.price = ask.price;
            row.bidSize = 0.0;
            row.askSize = ask.size;
            row.bidOrders = -1;
            row.askOrders = ask.orders;
            m_combined.push_back(row);
        }
        ++m_revision;
    }

    std::vector<Level> m_bidSlots;
    std::vector<Level> m_askSlots;
    std::vector<Level> m_bids;
    std::vector<Level> m_asks;
    std::vector<vc::MarketDepthLevel> m_combined;
    std::uint64_t m_revision = 0;
};

} // namespace vc::brokers::common
