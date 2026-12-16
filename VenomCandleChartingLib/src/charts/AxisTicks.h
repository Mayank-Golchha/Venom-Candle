#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "data/CandleSeries.h"
#include "data/Tick.h"

namespace vc {

struct PriceTicks {
    static constexpr std::size_t kCapacity = 64;
    std::array<double, kCapacity> values{};
    std::size_t count = 0;
    double step = 0.0;
};

struct TimeTick {
    std::int64_t index = 0;
    TimestampNs time = 0;
};

struct TimeTicks {
    static constexpr std::size_t kCapacity = 48;
    std::array<TimeTick, kCapacity> ticks{};
    std::size_t count = 0;
    std::int64_t stepCandles = 1;
};

// Chooses "nice" price levels spaced at least `minSpacingPx` apart.
PriceTicks computePriceTicks(double priceMin, double priceMax, double heightPx, double minSpacingPx);

// Chooses candle indices on a nice step so labels are at least
// `minSpacingPx` apart. Times come from the base candle series.
TimeTicks computeTimeTicks(const CandleSeries& series,
                           double leftIndex,
                           double pixelsPerCandle,
                           double widthPx,
                           double minSpacingPx);

} // namespace vc
