#pragma once
// NSE order book engine v2: single writer, no allocation in apply(), portable x86-64 / AArch64.
#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <stdexcept>

#if defined(__GNUC__) || defined(__clang__)
#define LQ_PREFETCH(p) __builtin_prefetch((p), 1, 3)
#else
#define LQ_PREFETCH(p) ((void)0)
#endif

namespace liquidity {

constexpr size_t   TOTAL_LEVELS   = 2048;
constexpr size_t   CENTER_LEVEL   = TOTAL_LEVELS / 2;
constexpr uint32_t TICKSIZE_PAISE = 5;

enum class Side : uint8_t { Bid = 0, Ask = 1 };

enum class MessageType : uint8_t {
    New = 'N', Modify = 'M', Cancel = 'X',
    Trade = 'T'   // reduces resting qty of orderId by `quantity`; pricePaise = trade price
};

struct MarketEvent {
    uint64_t    timestampNs = 0;
    uint64_t    orderId     = 0;
    uint32_t    token       = 0;
    uint32_t    pricePaise  = 0;
    uint32_t    quantity    = 0;
    MessageType type        = MessageType::New;
    Side        side        = Side::Bid;
};

constexpr uint64_t priceToTick(uint32_t pricePaise) noexcept { return pricePaise / TICKSIZE_PAISE; }

// 16 bytes (4 per cache line). Tick and side share one word (tick < 2^31).
struct Order {
    uint64_t orderId  = 0;
    uint32_t tickSide = 0;
    uint32_t quantity = 0;

    static constexpr uint32_t pack(uint64_t tick, Side s) noexcept {
        return static_cast<uint32_t>(tick) | (static_cast<uint32_t>(s) << 31);
    }
    uint64_t tick() const noexcept { return tickSide & 0x7FFFFFFFu; }
    Side     side() const noexcept { return static_cast<Side>(tickSide >> 31); }
};
static_assert(sizeof(Order) == 16);

// Level = plain uint32 quantity. qty==0 <=> level empty (orders always have qty>0),
// so no order counter is needed. 2 x 8 KB = 16 KB: fits in L1d.
struct alignas(64) OrderBook {
    static constexpr size_t WORDS = TOTAL_LEVELS / 64;

    int64_t  baseTick = 0;                 // tick at index 0
    uint32_t bids[TOTAL_LEVELS]{};
    uint32_t asks[TOTAL_LEVELS]{};
    uint64_t bidBits[WORDS]{};             // occupancy bitmaps -> O(1)-ish best bid/ask
    uint64_t askBits[WORDS]{};

    void setCenter(uint64_t centerTick) noexcept {
        baseTick = static_cast<int64_t>(centerTick) - static_cast<int64_t>(CENTER_LEVEL);
    }
    void clear() noexcept {
        std::memset(bids, 0, sizeof(bids));       std::memset(asks, 0, sizeof(asks));
        std::memset(bidBits, 0, sizeof(bidBits)); std::memset(askBits, 0, sizeof(askBits));
    }
    // Single unsigned compare (wraps correctly for ticks below the window).
    bool toIndex(uint64_t tick, size_t& idx) const noexcept {
        const uint64_t i = tick - static_cast<uint64_t>(baseTick);
        idx = static_cast<size_t>(i);
        return i < TOTAL_LEVELS;
    }
    void add(size_t idx, uint32_t q, Side s) noexcept {
        uint32_t* lv = s == Side::Bid ? bids : asks;
        uint64_t* bt = s == Side::Bid ? bidBits : askBits;
        if (lv[idx] == 0) bt[idx >> 6] |= 1ull << (idx & 63);
        lv[idx] += q;
    }
    bool sub(size_t idx, uint32_t q, Side s) noexcept {
        uint32_t* lv = s == Side::Bid ? bids : asks;
        uint64_t* bt = s == Side::Bid ? bidBits : askBits;
        if (lv[idx] < q) return false;
        lv[idx] -= q;
        if (lv[idx] == 0) bt[idx >> 6] &= ~(1ull << (idx & 63));
        return true;
    }
    int bestBidIndex() const noexcept {
        for (size_t w = WORDS; w-- > 0;)
            if (bidBits[w]) return int(w * 64 + 63 - std::countl_zero(bidBits[w]));
        return -1;
    }
    int bestAskIndex() const noexcept {
        for (size_t w = 0; w < WORDS; ++w)
            if (askBits[w]) return int(w * 64 + std::countr_zero(askBits[w]));
        return -1;
    }
};

// Open-addressing hash (linear probe, Fibonacci hash, backward-shift delete).
class OrderTracker {
    std::unique_ptr<Order[]> slots_;
    size_t capacity_ = 0, mask_ = 0, maxLoad_ = 0, count_ = 0;
    unsigned shift_ = 0;
    static constexpr uint64_t MUL = 11400714819323198485ULL;

    size_t indexOf(uint64_t id) const noexcept { return size_t((id * MUL) >> shift_); }

public:
    // `maxOpenOrders` is honoured: capacity is sized so 70% load still fits that many.
    explicit OrderTracker(size_t maxOpenOrders) {
        if (maxOpenOrders < 1 || maxOpenOrders > (size_t{1} << 29))
            throw std::invalid_argument("Invalid order capacity");
        capacity_ = std::bit_ceil(std::max<size_t>(2, (maxOpenOrders * 10 + 6) / 7));
        mask_     = capacity_ - 1;
        maxLoad_  = (capacity_ * 7) / 10;
        shift_    = 64 - std::countr_zero(capacity_);
        slots_    = std::make_unique<Order[]>(capacity_);
    }

    void prefetch(uint64_t id) const noexcept { LQ_PREFETCH(&slots_[indexOf(id)]); }

    Order* find(uint64_t id) noexcept {
        if (id == 0) return nullptr;
        size_t i = indexOf(id);
        for (;;) {                       // load factor <= 70% guarantees an empty slot
            Order& s = slots_[i];
            if (s.orderId == id) return &s;
            if (s.orderId == 0) return nullptr;
            i = (i + 1) & mask_;
        }
    }
    bool insert(const Order& o) noexcept {      // false on duplicate / full
        if (o.orderId == 0 || count_ >= maxLoad_) return false;
        size_t i = indexOf(o.orderId);
        for (;;) {
            Order& s = slots_[i];
            if (s.orderId == o.orderId) return false;
            if (s.orderId == 0) { s = o; ++count_; return true; }
            i = (i + 1) & mask_;
        }
    }
    bool erase(uint64_t id) noexcept {
        if (id == 0) return false;
        size_t i = indexOf(id);
        for (;;) {
            if (slots_[i].orderId == 0) return false;
            if (slots_[i].orderId == id) break;
            i = (i + 1) & mask_;
        }
        --count_;
        size_t hole = i, next = (hole + 1) & mask_;
        while (slots_[next].orderId != 0) {
            const size_t ideal = indexOf(slots_[next].orderId);
            if (((next - ideal) & mask_) >= ((next - hole) & mask_)) {
                slots_[hole] = slots_[next];
                hole = next;
            }
            next = (next + 1) & mask_;
        }
        slots_[hole].orderId = 0;
        return true;
    }
    template <class Fn> void forEach(Fn&& fn) const {
        for (size_t i = 0; i < capacity_; ++i)
            if (slots_[i].orderId != 0) fn(slots_[i]);
    }
    size_t size() const noexcept { return count_; }
    size_t capacity() const noexcept { return capacity_; }
};

// One instance per instrument, single writer.
// The tracker is the source of truth; the 2048-tick window is a *view* of it.
// Orders outside the window are tracked but not drawn, and reappear on rebuild.
class OrderBookEngine {
    uint32_t     token_;
    OrderTracker tracker_;
    OrderBook    book_;
    uint64_t     lastTradeTick_ = 0;
    bool         haveTrade_     = false;

    static bool validPrice(uint32_t p) noexcept { return p != 0 && p % TICKSIZE_PAISE == 0; }

    bool applyNew(const MarketEvent& e) noexcept {
        if (e.quantity == 0 || !validPrice(e.pricePaise)) return false;
        const uint64_t tick = priceToTick(e.pricePaise);
        size_t idx;
        // Empty book: just move the (empty) window; nothing to rebuild.
        if (tracker_.size() == 0 && !book_.toIndex(tick, idx)) book_.setCenter(tick);
        if (!tracker_.insert(Order{e.orderId, Order::pack(tick, e.side), e.quantity})) return false;
        if (book_.toIndex(tick, idx)) book_.add(idx, e.quantity, e.side);
        return true;                       // far-away orders never move the window
    }

    bool applyModify(const MarketEvent& e) noexcept {
        if (e.quantity == 0 || !validPrice(e.pricePaise)) return false;
        Order* o = tracker_.find(e.orderId);
        if (!o) return false;
        size_t idx;
        if (book_.toIndex(o->tick(), idx) && !book_.sub(idx, o->quantity, o->side())) return false;
        const uint64_t nt = priceToTick(e.pricePaise);
        o->tickSide = Order::pack(nt, e.side);
        o->quantity = e.quantity;
        if (book_.toIndex(nt, idx)) book_.add(idx, e.quantity, e.side);
        return true;
    }

    bool applyCancel(uint64_t id) noexcept {
        Order* o = tracker_.find(id);
        if (!o) return false;
        size_t idx;
        if (book_.toIndex(o->tick(), idx) && !book_.sub(idx, o->quantity, o->side())) return false;
        return tracker_.erase(id);
    }

    bool applyTrade(const MarketEvent& e) noexcept {
        if (validPrice(e.pricePaise)) { lastTradeTick_ = priceToTick(e.pricePaise); haveTrade_ = true; }
        if (e.orderId == 0) return true;
        Order* o = tracker_.find(e.orderId);
        if (!o || e.quantity == 0 || e.quantity > o->quantity) return false;
        size_t idx;
        if (book_.toIndex(o->tick(), idx) && !book_.sub(idx, e.quantity, o->side())) return false;
        o->quantity -= e.quantity;
        return o->quantity == 0 ? tracker_.erase(e.orderId) : true;
    }

    void rebuildAt(uint64_t centerTick) noexcept {   // O(capacity) - rare by design
        book_.clear();
        book_.setCenter(centerTick);
        tracker_.forEach([this](const Order& o) {
            size_t idx;
            if (book_.toIndex(o.tick(), idx)) book_.add(idx, o.quantity, o.side());
        });
    }

public:
    OrderBookEngine(uint32_t token, size_t maxOpenOrders, uint64_t initialCenterTick)
        : token_(token), tracker_(maxOpenOrders) { book_.setCenter(initialCenterTick); }

    bool apply(const MarketEvent& e) noexcept {
        if (e.token != token_) return false;
        switch (e.type) {
            case MessageType::New:    return applyNew(e);
            case MessageType::Modify: return applyModify(e);
            case MessageType::Cancel: return applyCancel(e.orderId);
            case MessageType::Trade:  return applyTrade(e);
        }
        return false;
    }

    // Hash-table prefetch a few events ahead hides most cache misses. Returns #accepted.
    size_t applyBatch(std::span<const MarketEvent> ev) noexcept {
        constexpr size_t D = 8;
        size_t ok = 0;
        for (size_t i = 0; i < ev.size(); ++i) {
            if (i + D < ev.size()) tracker_.prefetch(ev[i + D].orderId);
            ok += apply(ev[i]);
        }
        return ok;
    }

    // Call once per sample (before capture), NOT per event. Follows the market
    // (last trade, else mid) and only rebuilds when it leaves the middle half of the window.
    bool rebalance() noexcept {
        uint64_t ref;
        if (haveTrade_) {
            ref = lastTradeTick_;
        } else {
            const int bb = book_.bestBidIndex(), ba = book_.bestAskIndex();
            if (bb < 0 && ba < 0) return false;
            const int mid = (bb >= 0 && ba >= 0) ? (bb + ba) / 2 : std::max(bb, ba);
            ref = static_cast<uint64_t>(book_.baseTick + mid);
        }
        size_t idx;
        if (book_.toIndex(ref, idx) && idx >= TOTAL_LEVELS / 4 && idx < TOTAL_LEVELS * 3 / 4)
            return false;
        rebuildAt(ref);
        return true;
    }

    const OrderBook& book() const noexcept { return book_; }
    size_t openOrderCount() const noexcept { return tracker_.size(); }
};

} // namespace liquidity