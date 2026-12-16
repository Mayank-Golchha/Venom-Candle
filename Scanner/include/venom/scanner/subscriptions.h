#pragma once

#include "venom/scanner/types.h"

#include <algorithm>
#include <cstddef>
#include <span>
#include <unordered_set>
#include <vector>

namespace vc::scanner {

// Capacity supplied by the host application's broker adapter. The scanner
// library does not identify brokers or assume their limits.
struct SubscriptionCapacity {
    std::size_t maxActiveSymbols = 0;
    std::size_t reservedSymbols = 0;

    [[nodiscard]] constexpr std::size_t availableSymbols() const noexcept
    {
        return reservedSymbols >= maxActiveSymbols
            ? 0
            : maxActiveSymbols - reservedSymbols;
    }
};

struct SubscriptionSelection {
    // Preserves candidate order, which the host can use for its ranking.
    std::vector<InstrumentId> symbols;
    std::size_t skippedSymbols = 0;
    std::size_t reservedSymbols = 0;
};

// Applies a host-provided capacity to an already prioritized candidate list.
// This is only a selection helper; connection management and rotation belong
// to the host application's broker adapter.
class DynamicSubscriptionManager {
public:
    [[nodiscard]] static SubscriptionSelection select(
        std::span<const InstrumentId> prioritizedCandidates,
        SubscriptionCapacity capacity)
    {
        SubscriptionSelection result;
        result.reservedSymbols = capacity.reservedSymbols;

        const std::size_t limit = capacity.availableSymbols();
        result.symbols.reserve(std::min(limit, prioritizedCandidates.size()));
        std::unordered_set<InstrumentId> seen;
        seen.reserve(prioritizedCandidates.size());
        for (InstrumentId id : prioritizedCandidates) {
            if (!seen.insert(id).second) continue;
            if (result.symbols.size() == limit) {
                ++result.skippedSymbols;
                continue;
            }
            result.symbols.push_back(id);
        }
        return result;
    }
};

} // namespace vc::scanner
