// ignore this file dont read it,not part of project

// // it is assumed nse sends price in paise
// // Field	Meaning
// // Message type	N = New, M = Modify, X = Cancel
// // Timestamp	Exchange event timestamp
// // Order ID	Unique order reference
// // Token	Instrument identifier
// // Order type	B = Buy, S = Sell
// // Price	Integer price in paise
// // Quantity	Order quantity

// #pragma once

// #include <stdio.h>
// #include <vector>
// #include <inttypes.h>
// #include <array>
// #include <cstdint>
// #include <cstddef>
// #include <memory>
// #include <cassert>
// #include <bit>
// #include <new>
// #include <stdexcept>


// #define TOTALLEVELS 2048
// #define CENTERLEVEL (TOTALLEVELS / 2)

// #define TICKSIZE 0.05

// constexpr uint32_t TICKSIZE_PAISE = 5;



// class OrderTracker {
// public:
//     // 24 bytes total (vs 40 bytes originally) -> 2.66 orders per 64-byte cache line.
//     // orderId == 0 acts as the "empty slot" sentinel (NSE Order IDs are strictly > 0).
//     struct Order {
//         uint64_t orderId = 0;    // 8 bytes (0 = empty)
//         int32_t  pricePaise = 0; // 4 bytes (NSE CM prices are in integer paise; max ₹2.14 Cr)
//         uint32_t quantity = 0;   // 4 bytes (up to 4.29B shares)
//         uint8_t  side = 0;       // 1 byte  (0 = bid, 1 = ask)
//         uint8_t  pad[7]{};       // 7 bytes explicit padding
//     };
//     static_assert(sizeof(Order) == 24, "Order struct should be 24 bytes");

// private:
//     // Custom cache-line aligned deleter so slots[0] starts on a 64-byte boundary
//     struct AlignedDeleter {
//         void operator()(Order* ptr) const noexcept {
//             ::operator delete[](ptr, std::align_val_t{64});
//         }
//     };

//     std::unique_ptr<Order[], AlignedDeleter> slots;
//     size_t capacity;
//     size_t mask;
//     size_t maxLoad;
//     size_t count = 0;
//     uint32_t shift;

//     // Fibonacci hashing: 1-cycle multiply-shift vs 6-cycle SplitMix64.
//     // Scatters sequential NSE order IDs evenly across all buckets.
//     [[nodiscard]] inline size_t indexOf(uint64_t orderId) const noexcept {
//         return (orderId * 11400714819323198485ULL) >> shift;
//     }

// public:
//     explicit OrderTracker(size_t requestedCapacity) {
//         if (requestedCapacity < 2 ||
//             requestedCapacity > (size_t{1} << (sizeof(size_t) * 8 - 2))) {
//             throw std::invalid_argument("Invalid capacity");
//         }
//         // Round up to next power of 2 automatically so bitmasking never breaks
//         capacity = std::bit_ceil(requestedCapacity);
//         mask = capacity - 1;
//         // Cap at 70% load factor to prevent linear-probing latency spikes
//         maxLoad = (capacity * 7) / 10;
//         shift = 64 - std::countr_zero(capacity);

//         // Allocate 64-byte cache-aligned contiguous block and zero-initialize (orderId = 0)
//         Order* raw = new (std::align_val_t{64}) Order[capacity]();
//         slots.reset(raw);
//     }

//     [[nodiscard]] inline Order* find(uint64_t orderId) noexcept {
//         assert(orderId != 0 && "orderId 0 is reserved as empty sentinel");
//         size_t index = indexOf(orderId);

//         while (true) {
//             Order& slot = slots[index];
//             if (slot.orderId == orderId) [[likely]]
//                 return &slot;
//             if (slot.orderId == 0)
//                 return nullptr;

//             index = (index + 1) & mask;
//         }
//     }

//     inline bool insert(const Order& order) noexcept {
//         assert(order.orderId != 0 && "orderId 0 is reserved as empty sentinel");
//         if (count >= maxLoad) [[unlikely]]
//             return false;

//         size_t index = indexOf(order.orderId);

//         while (true) {
//             Order& slot = slots[index];
//             if (slot.orderId == 0) [[likely]] {
//                 slot = order;
//                 ++count;
//                 return true;
//             }
//             if (slot.orderId == order.orderId) [[unlikely]]
//                 return false;

//             index = (index + 1) & mask;
//         }
//     }

//     // True backward-shift deletion: shifts displaced entries directly without re-calling insert()
//     inline bool erase(uint64_t orderId) noexcept {
//         assert(orderId != 0 && "orderId 0 is reserved as empty sentinel");
//         size_t index = indexOf(orderId);

//         while (true) {
//             Order& slot = slots[index];
//             if (slot.orderId == 0)
//                 return false;

//             if (slot.orderId == orderId) {
//                 --count;
//                 size_t hole = index;
//                 size_t next = (hole + 1) & mask;

//                 while (slots[next].orderId != 0) {
//                     size_t ideal = indexOf(slots[next].orderId);
//                     // Check if 'next' is cyclically at or after 'hole' relative to its ideal home
//                     if (((next - ideal) & mask) >= ((next - hole) & mask)) {
//                         slots[hole] = slots[next];
//                         hole = next;
//                     }
//                     next = (next + 1) & mask;
//                 }

//                 slots[hole].orderId = 0;
//                 return true;
//             }

//             index = (index + 1) & mask;
//         }
//     }

//     // Fast daily reset between NSE trading sessions without reallocating memory
//     void clear() noexcept {
//         for (size_t i = 0; i < capacity; ++i) {
//             slots[i].orderId = 0;
//         }
//         count = 0;
//     }

//     [[nodiscard]] size_t size() const noexcept { return count; }
//     [[nodiscard]] size_t bucket_count() const noexcept { return capacity; }
// };

// struct BookLevel{
//     uint64_t quantity = 0;
//     uint32_t orderCount = 0;
// };

// struct OrderBook{
//     uint64_t basePriceTick = 0; // the first element of book eg : base price be 1000, and tick be 0.05 then it be 20000
//     BookLevel bids[TOTALLEVELS];
//     BookLevel asks[TOTALLEVELS];
// };


// // uint64_t priceToTick(double price, double tickSize) {
// //     // price and tick size of same unit, eg price and ticksize both in paise
// //     return static_cast<uint64_t>(price / tickSize);
// // }


// constexpr uint64_t priceToTick(uint64_t pricePaise) noexcept {
//     return pricePaise / TICKSIZE_PAISE;
// }

// bool priceToIndex(const OrderBook& book, uint64_t priceTick, int& index) {
//     int64_t offset = static_cast<int64_t>(priceTick) - static_cast<int64_t>(book.basePriceTick);
//     int64_t result = CENTERLEVEL + offset;

//     if (result < 0 || result >= TOTALLEVELS) return false;

//     index = static_cast<int>(result);
//     return true;
// }

// bool addBid(OrderBook& book,uint64_t priceTick,uint64_t quantity){
//     int index;

//     if (!priceToIndex(book,priceTick,index)) return false;

//     book.bids[index].quantity += quantity;
//     book.bids[index].orderCount++;

//     return true;
// }


// bool addAsk(OrderBook& book,uint64_t priceTick,uint64_t quantity){
//     int index;

//     if (!priceToIndex(book,priceTick,index)) return false;

//     book.asks[index].quantity += quantity;
//     book.asks[index].orderCount++;

//     return true;
// }


