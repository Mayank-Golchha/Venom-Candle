// Dynamically discoverable broker data capabilities.
//
// Downstream modules should query this declaration instead of assuming every
// broker provides the same depth size, options chain, Greeks or history. A
// broker that supplies only five real depth levels reports 5/5 and publishes
// exactly five levels; no padding is performed anywhere in the framework.
#pragma once

#include <cstddef>

namespace vc::brokers {

struct BrokerCapabilities {
    // Maximum real levels per side. 0 means the provider has no depth feed.
    // These are maxima, not a fixed universal size: the adapter may publish
    // fewer levels for a particular instrument or update.
    std::size_t maxBidDepth = 0;
    std::size_t maxAskDepth = 0;

    bool supportsLiveTicks = false;
    bool supportsMarketDepth = false;
    bool supportsVariableDepth = false; // fewer levels than the maximum are valid
    bool supportsHistoricalTicks = false;
    bool supportsHistoricalCandles = false;
    bool supportsOptionsChain = false;
    bool supportsGreeks = false;
    bool supportsOrderUpdates = false;
    bool supportsRestQuotes = false;
    bool supportsInstrumentSearch = false;
    bool supportsOptionFlowTrades = false;
    bool supportsReconnect = false;
    bool supportsBinaryProtocol = false;
    bool supportsJsonProtocol = false;

    [[nodiscard]] constexpr bool hasDepth() const noexcept {
        return supportsMarketDepth && (maxBidDepth > 0 || maxAskDepth > 0);
    }
    [[nodiscard]] constexpr std::size_t maxDepthLevels() const noexcept {
        return maxBidDepth > maxAskDepth ? maxBidDepth : maxAskDepth;
    }
};

} // namespace vc::brokers
