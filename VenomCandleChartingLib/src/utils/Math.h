#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace vc {

template <typename T>
constexpr T clampValue(T value, T low, T high) noexcept
{
    return value < low ? low : (value > high ? high : value);
}

// Floor division that works for negative numerators as well.
constexpr std::int64_t floorDiv(std::int64_t numerator, std::int64_t denominator) noexcept
{
    const std::int64_t quotient = numerator / denominator;
    const std::int64_t remainder = numerator % denominator;
    return (remainder != 0 && ((remainder < 0) != (denominator < 0))) ? quotient - 1 : quotient;
}

// Rounds `raw` up to the next "nice" number (1, 2, 2.5 or 5 times a power of ten).
inline double nicePriceStep(double raw) noexcept
{
    if (!(raw > 0.0) || !std::isfinite(raw)) {
        return 1.0;
    }

    const double exponent = std::floor(std::log10(raw));
    const double base = std::pow(10.0, exponent);
    const double fraction = raw / base;

    double nice = 10.0;
    if (fraction <= 1.0) {
        nice = 1.0;
    } else if (fraction <= 2.0) {
        nice = 2.0;
    } else if (fraction <= 2.5) {
        nice = 2.5;
    } else if (fraction <= 5.0) {
        nice = 5.0;
    }
    return nice * base;
}

// Rounds `raw` up to the next nice integer step (1, 2 or 5 times a power of ten).
inline std::int64_t niceIndexStep(double raw) noexcept
{
    if (!(raw > 0.0) || !std::isfinite(raw)) {
        return 1;
    }

    const double exponent = std::floor(std::log10(raw));
    const double base = std::pow(10.0, exponent);
    const double fraction = raw / base;

    double nice = 10.0;
    if (fraction <= 1.0) {
        nice = 1.0;
    } else if (fraction <= 2.0) {
        nice = 2.0;
    } else if (fraction <= 5.0) {
        nice = 5.0;
    }
    return static_cast<std::int64_t>(std::llround(nice * base));
}

} // namespace vc
