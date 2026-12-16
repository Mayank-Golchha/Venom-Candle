#include "charts/AxisTicks.h"

#include <algorithm>
#include <cmath>

#include "utils/Math.h"

namespace vc {

PriceTicks computePriceTicks(double priceMin, double priceMax, double heightPx, double minSpacingPx)
{
    PriceTicks result;
    if (!std::isfinite(priceMin) || !std::isfinite(priceMax) || heightPx <= 0.0 || minSpacingPx <= 0.0) {
        return result;
    }

    if (priceMax < priceMin) {
        std::swap(priceMin, priceMax);
    }

    const double range = priceMax - priceMin;
    if (range <= 0.0) {
        return result;
    }

    const double rawStep = range * minSpacingPx / heightPx;
    result.step = nicePriceStep(rawStep);
    if (!(result.step > 0.0)) {
        return result;
    }

    const double first = std::ceil(priceMin / result.step) * result.step;
    for (std::size_t i = 0; i < PriceTicks::kCapacity; ++i) {
        const double value = first + static_cast<double>(i) * result.step;
        if (value > priceMax + result.step * 1e-6) {
            break;
        }
        result.values[result.count++] = value;
    }
    return result;
}

TimeTicks computeTimeTicks(const CandleSeries& series,
                           double leftIndex,
                           double pixelsPerCandle,
                           double widthPx,
                           double minSpacingPx)
{
    TimeTicks result;
    if (series.empty() || !(pixelsPerCandle > 0.0) || widthPx <= 0.0 || minSpacingPx <= 0.0) {
        return result;
    }

    const double minimumCandles = minSpacingPx / pixelsPerCandle;
    result.stepCandles = std::max<std::int64_t>(1, niceIndexStep(minimumCandles));

    const double visible = widthPx / pixelsPerCandle;
    const double firstRaw = std::ceil(leftIndex / static_cast<double>(result.stepCandles)) * static_cast<double>(result.stepCandles);
    const double lastRaw = leftIndex + visible;

    for (std::int64_t index = static_cast<std::int64_t>(firstRaw);
         static_cast<double>(index) <= lastRaw && result.count < TimeTicks::kCapacity;
         index += result.stepCandles) {
        if (index < 0) {
            continue;
        }
        const std::size_t candleIndex = static_cast<std::size_t>(index);
        if (candleIndex >= series.size()) {
            break;
        }
        result.ticks[result.count++] = TimeTick{index, series[candleIndex].openTime};
    }
    return result;
}

} // namespace vc
