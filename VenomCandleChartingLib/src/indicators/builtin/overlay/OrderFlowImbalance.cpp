#include "indicators/builtin/overlay/OrderFlowImbalance.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace vc {

OrderFlowImbalance::OrderFlowImbalance()
{
    addFloatParam("Imbalance threshold", &m_imbalanceThreshold, 0.01f, 1.0f, "%.2f");
}

void OrderFlowImbalance::computeAll(const CandleSeries& series,
                                    const FootprintView& footprints,
                                    const OptionGreeksView& greeks,
                                    const MarketDepthView& depth)
{
    (void)series;
    (void)footprints;
    (void)greeks;

    const auto levels = depth.levels();
    double bidVolume = 0.0;
    double askVolume = 0.0;
    for (const auto& level : levels) {
        if (std::isfinite(level.bidSize) && level.bidSize > 0.0) bidVolume += level.bidSize;
        if (std::isfinite(level.askSize) && level.askSize > 0.0) askVolume += level.askSize;
    }

    OverlayStatusBadge badge;
    badge.fillColor = {0.19f, 0.21f, 0.25f, 0.96f};
    badge.textColor = {0.84f, 0.87f, 0.91f, 1.0f};
    if (bidVolume <= 0.0 && askVolume <= 0.0) {
        badge.text = "OBI: -- (NO DATA)";
    } else {
        const double total = bidVolume + askVolume;
        const double obi = total > 0.0 ? (bidVolume - askVolume) / total : 0.0;
        const bool imbalanced = std::abs(obi) >= std::clamp<double>(m_imbalanceThreshold, 0.01, 1.0);
        char text[64];
        if (imbalanced) {
            std::snprintf(text, sizeof(text), "Imbalance: YES  OBI %+.3f", obi);
            badge.text = text;
        } else {
            std::snprintf(text, sizeof(text), "Imbalance: NO  OBI %+.3f", obi);
            badge.text = text;
        }
        if (obi > 0.0 && imbalanced) {
            badge.fillColor = {0.10f, 0.34f, 0.28f, 0.98f};
            badge.textColor = {0.60f, 0.97f, 0.79f, 1.0f};
        } else if (obi < 0.0 && imbalanced) {
            badge.fillColor = {0.42f, 0.20f, 0.23f, 0.98f};
            badge.textColor = {1.0f, 0.70f, 0.72f, 1.0f};
        }
    }
    setPendingStatusBadge(std::move(badge));
}

} // namespace vc
