#include "venom/scanner/ranking.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace vc::scanner {
namespace {

bool better(double a, double b, bool ascending)
{
    return ascending ? a < b : a > b;
}

} // namespace

Result<std::vector<RankedInstrument>> rankValues(std::span<const InstrumentId> ids,
                                                  std::span<const Value> values,
                                                  const RankOptions& options)
{
    if (ids.size() != values.size()) {
        return std::string("rankValues requires one value per instrument id");
    }

    std::vector<RankedInstrument> out(ids.size());
    for (std::size_t i = 0; i < ids.size(); ++i) {
        out[i].id = ids[i];
        out[i].value = values[i].valid ? values[i].number : kNaN;
        out[i].valid = values[i].valid;
    }

    std::vector<std::size_t> valid;
    valid.reserve(ids.size());
    for (std::size_t i = 0; i < values.size(); ++i) {
        if (values[i].valid) valid.push_back(i);
    }

    if (valid.size() < options.minimumSampleSize || valid.empty()) {
        for (auto& item : out) item.valid = false;
        return out;
    }

    std::sort(valid.begin(), valid.end(), [&](std::size_t a, std::size_t b) {
        const double va = values[a].number;
        const double vb = values[b].number;
        if (va != vb) return better(va, vb, options.ascending);
        return ids[a] < ids[b];
    });

    // Competition ranking: equal values share a rank and the next distinct
    // value continues at its positional index (1, 1, 3, ...).
    std::size_t rank = 0;
    for (std::size_t position = 0; position < valid.size(); ++position) {
        const std::size_t index = valid[position];
        if (position == 0 || values[index].number != values[valid[position - 1]].number) {
            rank = position + 1;
        }
        out[index].rank = rank;
    }

    // Percentile rank with midpoint handling for ties. Higher is better
    // according to the requested direction.
    std::vector<double> sorted;
    sorted.reserve(valid.size());
    for (std::size_t index : valid) sorted.push_back(values[index].number);

    const double count = static_cast<double>(sorted.size());
    for (std::size_t index : valid) {
        const double value = values[index].number;
        std::size_t worse = 0;
        std::size_t equal = 0;
        for (double candidate : sorted) {
            if (candidate == value) {
                ++equal;
            } else if (better(value, candidate, options.ascending)) {
                ++worse;
            }
        }
        out[index].percentile = (static_cast<double>(worse) + 0.5 * static_cast<double>(equal)) /
                                count * 100.0;
    }

    if (options.computeZScore && valid.size() > 1) {
        double sum = 0.0;
        for (std::size_t index : valid) sum += values[index].number;
        const double mean = sum / count;
        double variance = 0.0;
        for (std::size_t index : valid) {
            const double delta = values[index].number - mean;
            variance += delta * delta;
        }
        variance /= (count - 1.0);
        const double deviation = variance > 0.0 ? std::sqrt(variance) : 0.0;
        for (std::size_t index : valid) {
            out[index].zscore = deviation > 0.0 ? (values[index].number - mean) / deviation : 0.0;
        }
    }

    if (options.limit > 0) {
        for (std::size_t index : valid) {
            if (out[index].rank > options.limit) {
                out[index].rank = 0;
                out[index].percentile = kNaN;
                out[index].zscore = kNaN;
            }
        }
    }

    if (!options.computePercentile) {
        for (auto& item : out) item.percentile = kNaN;
    }
    if (!options.computeZScore) {
        for (auto& item : out) item.zscore = kNaN;
    }

    return out;
}

Result<std::vector<Value>> compositeScore(std::span<const ScoreTerm> terms,
                                           bool normalize,
                                           bool requireAll)
{
    if (terms.empty()) {
        return std::string("compositeScore requires at least one term");
    }

    const std::size_t count = terms.front().values.size();
    for (const auto& term : terms) {
        if (term.values.size() != count) {
            return std::string("compositeScore terms must have equal lengths");
        }
    }

    std::vector<double> minimum(terms.size(), kNaN);
    std::vector<double> maximum(terms.size(), kNaN);
    if (normalize) {
        for (std::size_t t = 0; t < terms.size(); ++t) {
            for (const auto& value : terms[t].values) {
                if (!value.valid) continue;
                if (!std::isfinite(minimum[t]) || value.number < minimum[t]) minimum[t] = value.number;
                if (!std::isfinite(maximum[t]) || value.number > maximum[t]) maximum[t] = value.number;
            }
        }
    }

    std::vector<Value> out(count, Value::missing());
    for (std::size_t i = 0; i < count; ++i) {
        double weighted = 0.0;
        double weightSum = 0.0;
        bool missing = false;
        for (std::size_t t = 0; t < terms.size(); ++t) {
            const Value& value = terms[t].values[i];
            if (!value.valid) {
                if (requireAll) {
                    missing = true;
                    break;
                }
                continue;
            }
            double number = value.number;
            if (normalize) {
                const double range = maximum[t] - minimum[t];
                number = range > 0.0 ? (number - minimum[t]) / range : 0.5;
            }
            weighted += number * terms[t].weight;
            weightSum += terms[t].weight;
        }
        if (missing || weightSum == 0.0) continue;
        const double score = weighted / weightSum;
        if (std::isfinite(score)) out[i] = Value::of(score);
    }
    return out;
}

} // namespace vc::scanner
