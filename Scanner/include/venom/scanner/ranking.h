#pragma once

#include "venom/scanner/result.h"
#include "venom/scanner/types.h"

#include <cstddef>
#include <span>
#include <vector>

namespace vc::scanner {

struct RankOptions {
    bool ascending = false;
    std::size_t limit = 0;
    bool computePercentile = true;
    bool computeZScore = true;
    std::size_t minimumSampleSize = 1;
};

struct RankedInstrument {
    InstrumentId id = kInvalidInstrument;
    double value = kNaN;
    bool valid = false;
    std::size_t rank = 0;      // competition rank: 1,1,3
    double percentile = kNaN;  // 0..100, higher is better
    double zscore = kNaN;
};

// Cross-sectional ranking. Invalid values are placed after valid values and
// receive rank 0. Ties are broken deterministically by instrument id.
[[nodiscard]] Result<std::vector<RankedInstrument>> rankValues(
    std::span<const InstrumentId> ids,
    std::span<const Value> values,
    const RankOptions& options = {});

struct ScoreTerm {
    double weight = 1.0;
    std::span<const Value> values;
};

// Composite scores. Each term is min-max normalized across the universe by
// default. A missing term is skipped and its weight is redistributed among
// available terms; if requireAll is true the score is missing instead.
[[nodiscard]] Result<std::vector<Value>> compositeScore(
    std::span<const ScoreTerm> terms,
    bool normalize = true,
    bool requireAll = false);

} // namespace vc::scanner
