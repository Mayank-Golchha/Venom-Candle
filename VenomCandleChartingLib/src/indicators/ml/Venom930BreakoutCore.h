#pragma once

#include <vector>

namespace vc::ml::ivb {

struct Bar {
    int ymd = 0;
    int minute = 0;
    double open = 0.0;
    double high = 0.0;
    double low = 0.0;
    double close = 0.0;
    double volume = 0.0;
};

struct Projection {
    bool withMove = false;
    double price = 0.0;
    double probability = 0.0;
};

struct DayLevels {
    int ymd = 0;
    double orh = 0.0;
    double orl = 0.0;
    double mid = 0.0;
    double stopUpBreak = 0.0;
    double stopDownBreak = 0.0;
    std::vector<Projection> projections;
};

// Runs the original IVB engine and returns only validated chart levels.
// The implementation is kept in a separate translation unit so no IVB
// internals or CSV/command-line interface are exposed to the application.
[[nodiscard]] std::vector<DayLevels> calculate(const std::vector<Bar>& bars);

} // namespace vc::ml::ivb
