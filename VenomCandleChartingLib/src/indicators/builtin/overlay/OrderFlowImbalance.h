#pragma once

#include "indicators/api/OverlayIndicator.h"

namespace vc {

// Compares total bid and ask size in the supplied depth snapshot and publishes
// a compact status badge on the chart.
class OrderFlowImbalance final : public OverlayIndicator {
public:
    OrderFlowImbalance();
    [[nodiscard]] std::string_view name() const noexcept override { return "Order Flow Imbalance"; }
    [[nodiscard]] bool usesMarketDepth() const noexcept override { return true; }

protected:
    void computeAll(const CandleSeries& series, const FootprintView& footprints,
                    const OptionGreeksView& greeks, const MarketDepthView& depth) override;

private:
    float m_imbalanceThreshold = 0.20f;
};

} // namespace vc
