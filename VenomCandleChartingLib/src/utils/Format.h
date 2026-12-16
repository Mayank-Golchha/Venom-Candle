#pragma once

#include <cstddef>
#include <string>

namespace vc::format {

// Number of fractional digits needed to print values on a `step` grid.
int priceDecimals(double step);

std::string price(double value, double step);

// Adds thousands separators to a non-negative integer.
std::string count(std::size_t value);

} // namespace vc::format
