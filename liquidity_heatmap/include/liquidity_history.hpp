#pragma once
// Lock-free single-writer / single-reader heatmap history.
// One 16-bit cell per (time column, price row), SIMD-built, portable x86-64 + AArch64.
#include "order_book.hpp"

#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <stdexcept>

#if (defined(__x86_64__) || defined(_M_X64)) && (defined(__GNUC__) || defined(__clang__))
#include <immintrin.h>
#define LQ_X86_AVX2 1
#endif
#if defined(__aarch64__)
#include <arm_neon.h>
#define LQ_NEON 1
#endif

namespace liquidity {

// ---- 16-bit "mini-float" quantity code --------------------------------------------
// q < 4096 -> exact. Above that: ~11 bits mantissa, +2048 per doubling (0.05% error).
// Monotonic, max code 45055. Built from float bits so SIMD needs no clz/lzcnt.
// The GPU shader can decode it the same way (see decodeQuantity).
inline uint16_t encodeQuantity(uint32_t q) noexcept {
    if (q < 2048) return static_cast<uint16_t>(q);
    if (q > 0x7FFFFFFFu) q = 0x7FFFFFFFu;
    const uint32_t b = std::bit_cast<uint32_t>(static_cast<float>(q));
    return static_cast<uint16_t>(((b >> 12) - (138u << 11)) + 2048);
}
inline uint32_t decodeQuantity(uint16_t v) noexcept {
    if (v < 2048) return v;
    const uint32_t b = (static_cast<uint32_t>(v - 2048) + (138u << 11)) << 12;
    return static_cast<uint32_t>(std::bit_cast<float>(b));
}

// out[i] = encode(sat(bid[i] + ask[i])). Bid/ask rows don't overlap in an uncrossed
// book, so one plane is enough; colour by best bid/ask row at render time.
inline void combineScalar(const uint32_t* b, const uint32_t* a, uint16_t* out, size_t n) noexcept {
    for (size_t i = 0; i < n; ++i) {
        uint64_t s = uint64_t{b[i]} + a[i];
        if (s > 0x7FFFFFFFu) s = 0x7FFFFFFFu;
        out[i] = encodeQuantity(static_cast<uint32_t>(s));
    }
}

#if defined(LQ_X86_AVX2)
__attribute__((target("avx2"))) inline __m256i lqEncAvx2(const uint32_t* pb, const uint32_t* pa) noexcept {
    const __m256i cap = _mm256_set1_epi32(0x7FFFFFFF);
    __m256i x = _mm256_add_epi32(
        _mm256_min_epu32(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(pb)), cap),
        _mm256_min_epu32(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(pa)), cap));
    x = _mm256_min_epu32(x, cap);
    const __m256i bits = _mm256_castps_si256(_mm256_cvtepi32_ps(x));
    __m256i e = _mm256_sub_epi32(_mm256_srli_epi32(bits, 12), _mm256_set1_epi32(138 << 11));
    e = _mm256_add_epi32(e, _mm256_set1_epi32(2048));
    return _mm256_blendv_epi8(x, e, _mm256_cmpgt_epi32(x, _mm256_set1_epi32(2047)));
}
__attribute__((target("avx2"))) inline void combineAvx2(const uint32_t* b, const uint32_t* a,
                                                         uint16_t* out, size_t n) noexcept {
    size_t i = 0;
    for (; i + 16 <= n; i += 16) {
        const __m256i lo = lqEncAvx2(b + i, a + i);
        const __m256i hi = lqEncAvx2(b + i + 8, a + i + 8);
        __m256i p = _mm256_packus_epi32(lo, hi);
        p = _mm256_permute4x64_epi64(p, 0xD8);
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(out + i), p);
    }
    combineScalar(b + i, a + i, out + i, n - i);
}
#endif

#if defined(LQ_NEON)
inline uint32x4_t lqEncNeon(const uint32_t* pb, const uint32_t* pa) noexcept {
    const uint32x4_t cap = vdupq_n_u32(0x7FFFFFFFu);
    uint32x4_t x = vaddq_u32(vminq_u32(vld1q_u32(pb), cap), vminq_u32(vld1q_u32(pa), cap));
    x = vminq_u32(x, cap);
    const uint32x4_t bits = vreinterpretq_u32_f32(vcvtq_f32_u32(x));
    uint32x4_t e = vsubq_u32(vshrq_n_u32(bits, 12), vdupq_n_u32(138u << 11));
    e = vaddq_u32(e, vdupq_n_u32(2048));
    return vbslq_u32(vcgtq_u32(x, vdupq_n_u32(2047)), e, x);
}
inline void combineNeon(const uint32_t* b, const uint32_t* a, uint16_t* out, size_t n) noexcept {
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        const uint16x4_t l = vmovn_u32(lqEncNeon(b + i, a + i));
        const uint16x4_t h = vmovn_u32(lqEncNeon(b + i + 4, a + i + 4));
        vst1q_u16(out + i, vcombine_u16(l, h));
    }
    combineScalar(b + i, a + i, out + i, n - i);
}
#endif

using CombineFn = void (*)(const uint32_t*, const uint32_t*, uint16_t*, size_t) noexcept;

inline CombineFn selectCombineKernel() noexcept {
#if defined(LQ_X86_AVX2)
    __builtin_cpu_init();
    if (__builtin_cpu_supports("avx2")) return combineAvx2;
#endif
#if defined(LQ_NEON)
    return combineNeon;   // NEON is mandatory on AArch64
#endif
    return combineScalar;
}
inline const CombineFn combineKernel = selectCombineKernel();

struct ColumnInfo {
    uint64_t timestampNs = 0;
    int32_t  bestBidRow  = -1;   // row index inside the history, -1 = none / outside
    int32_t  bestAskRow  = -1;
};

class LiquidityHistory {
    const size_t  columns_, levels_;
    const int64_t originTick_;
    std::unique_ptr<uint16_t[]>   cells_;   // uninitialised: untouched pages cost no RAM
    std::unique_ptr<ColumnInfo[]> info_;
    std::atomic<uint64_t> begin_{0};        // seq the writer has started
    std::atomic<uint64_t> published_{0};    // seqs [0, published_) are complete

    int32_t rowOf(int64_t tick) const noexcept {
        const int64_t r = tick - originTick_;
        return (r >= 0 && r < static_cast<int64_t>(levels_)) ? static_cast<int32_t>(r) : -1;
    }

public:
    LiquidityHistory(size_t columns, size_t priceLevels, uint64_t priceOriginTick)
        : columns_(columns), levels_(priceLevels), originTick_(static_cast<int64_t>(priceOriginTick)) {
        if (columns == 0 || priceLevels == 0) throw std::invalid_argument("Invalid history dimensions");
        if (columns > SIZE_MAX / priceLevels / sizeof(uint16_t)) throw std::length_error("overflow");
        cells_.reset(new uint16_t[columns * priceLevels]);
        info_ = std::make_unique<ColumnInfo[]>(columns);
    }

    // WRITER thread only (the one owning OrderBookEngine). Wait-free, no allocation.
    void capture(uint64_t timestampNs, const OrderBook& book) noexcept {
        const uint64_t seq = published_.load(std::memory_order_relaxed);
        begin_.store(seq, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);   // begin_ visible before data writes

        const size_t col = static_cast<size_t>(seq % columns_);
        uint16_t* dst = cells_.get() + col * levels_;

        const int64_t L = static_cast<int64_t>(levels_);
        const int64_t lo = std::max(book.baseTick, originTick_);
        const int64_t hi = std::min(book.baseTick + static_cast<int64_t>(TOTAL_LEVELS), originTick_ + L);
        if (lo >= hi) {
            std::memset(dst, 0, levels_ * sizeof(uint16_t));
        } else {
            std::memset(dst, 0, static_cast<size_t>(lo - originTick_) * sizeof(uint16_t));
            combineKernel(book.bids + (lo - book.baseTick), book.asks + (lo - book.baseTick),
                          dst + (lo - originTick_), static_cast<size_t>(hi - lo));
            std::memset(dst + (hi - originTick_), 0, static_cast<size_t>(originTick_ + L - hi) * sizeof(uint16_t));
        }

        ColumnInfo ci;
        ci.timestampNs = timestampNs;
        if (int bb = book.bestBidIndex(); bb >= 0) ci.bestBidRow = rowOf(book.baseTick + bb);
        if (int ba = book.bestAskIndex(); ba >= 0) ci.bestAskRow = rowOf(book.baseTick + ba);
        info_[col] = ci;

        published_.store(seq + 1, std::memory_order_release);
    }

    // READER thread (renderer). Absolute sequence numbers: ask for what you haven't uploaded
    // yet (lastSeen..published()) and push only those to the GPU texture. No locks.
    // Returns false if seq isn't complete yet or was overwritten while copying.
    bool readColumn(uint64_t seq, std::span<uint16_t> dst, ColumnInfo& out) const noexcept {
        if (dst.size() < levels_) return false;
        if (seq >= published_.load(std::memory_order_acquire)) return false;
        const size_t col = static_cast<size_t>(seq % columns_);
        std::memcpy(dst.data(), cells_.get() + col * levels_, levels_ * sizeof(uint16_t));
        out = info_[col];
        std::atomic_thread_fence(std::memory_order_acquire);
        return seq + columns_ > begin_.load(std::memory_order_relaxed);   // still intact?
    }

    uint64_t published()  const noexcept { return published_.load(std::memory_order_acquire); }
    size_t   capacity()   const noexcept { return columns_; }
    size_t   priceLevels() const noexcept { return levels_; }
    uint64_t priceOriginTick() const noexcept { return static_cast<uint64_t>(originTick_); }
    size_t   memoryBytes() const noexcept { return columns_ * levels_ * sizeof(uint16_t) + columns_ * sizeof(ColumnInfo); }
};

class LiquiditySampler {
    LiquidityHistory& history_;
    const uint64_t intervalNs_;
    uint64_t nextNs_ = 0;
    bool started_ = false;
public:
    LiquiditySampler(LiquidityHistory& h, uint64_t intervalNs) : history_(h), intervalNs_(intervalNs) {
        if (intervalNs == 0) throw std::invalid_argument("Invalid sampling interval");
    }
    // Rebalances the window (cheap check) and captures when due.
    bool captureIfDue(uint64_t tsNs, OrderBookEngine& engine) noexcept {
        if (started_ && tsNs < nextNs_) return false;
        engine.rebalance();
        history_.capture(tsNs, engine.book());
        started_ = true;
        nextNs_ = tsNs + intervalNs_;
        return true;
    }
    void reset() noexcept { started_ = false; nextNs_ = 0; }
};

} // namespace liquidity