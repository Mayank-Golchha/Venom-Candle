#pragma once

#include <cstdint>
#include <string>

namespace vc {

// A small dated marker rendered against the chart's visible time range.
// New event sources can provide these without adding a renderer-specific path.
struct ChartEventTag {
    std::string date;       // ISO yyyy-mm-dd
    std::string label;      // short text inside marker, e.g. "R" or "D"
    std::string title;      // popup heading
    std::string details;    // popup body
    std::uint8_t red = 0;
    std::uint8_t green = 151;
    std::uint8_t blue = 121;
};

} // namespace vc
