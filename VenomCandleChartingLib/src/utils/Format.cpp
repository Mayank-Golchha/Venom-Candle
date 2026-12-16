#include "utils/Format.h"

#include <cmath>
#include <cstdio>

namespace vc::format {

int priceDecimals(double step)
{
    if (!(step > 0.0) || !std::isfinite(step)) {
        return 2;
    }

    for (int decimals = 0; decimals <= 8; ++decimals) {
        const double scaled = step * std::pow(10.0, decimals);
        if (std::abs(scaled - std::round(scaled)) < 1e-7) {
            return decimals;
        }
    }
    return 8;
}

std::string price(double value, double step)
{
    const int decimals = priceDecimals(step);
    char buffer[48];
    std::snprintf(buffer, sizeof(buffer), "%.*f", decimals, value);
    return std::string(buffer);
}

std::string count(std::size_t value)
{
    char raw[32];
    std::snprintf(raw, sizeof(raw), "%zu", value);

    std::string digits(raw);
    std::string result;
    result.reserve(digits.size() + digits.size() / 3);

    const std::size_t firstGroup = digits.size() % 3 == 0 ? 3 : digits.size() % 3;
    for (std::size_t i = 0; i < digits.size(); ++i) {
        if (i == firstGroup || (i > firstGroup && (i - firstGroup) % 3 == 0)) {
            result.push_back(',');
        }
        result.push_back(digits[i]);
    }
    return result;
}

} // namespace vc::format
