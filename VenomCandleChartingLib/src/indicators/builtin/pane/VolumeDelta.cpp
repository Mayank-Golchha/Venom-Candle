#include "indicators/builtin/pane/VolumeDelta.h"

#include <algorithm>
#include <cmath>

#include "data/CandleSeries.h"

namespace vc {

VolumeDelta::VolumeDelta()
{
    addColorParam("Positive color", &m_positiveColor);
    addColorParam("Negative color", &m_negativeColor);
}

void VolumeDelta::computeAll(const CandleSeries& series, const FootprintView& footprints)
{
    m_pendingBars.clear();
    m_pendingBars.reserve(series.size());
    for (std::size_t i = 0; i < series.size(); ++i) {
        (void)footprints;
        const double delta = series[i].bullish() ? series[i].volume : -series[i].volume;
        m_pendingBars.push_back({i, delta, delta >= 0.0 ? m_positiveColor : m_negativeColor});
    }
}

void VolumeDelta::computeValueRange(double& outMin, double& outMax) const
{
    outMin = 0.0;
    outMax = 0.0;
    for (const auto& bar : bars()) {
        outMin = std::min(outMin, bar.value);
        outMax = std::max(outMax, bar.value);
    }
    const double extent = std::max(std::abs(outMin), std::abs(outMax));
    const double pad = extent > 0.0 ? extent * 0.05 : 1.0;
    outMin -= pad;
    outMax += pad;
}

void VolumeDelta::computeVisibleValueRange(std::size_t firstIndex, std::size_t lastIndex,
                                           double& outMin, double& outMax) const
{
    outMin = 0.0;
    outMax = 0.0;
    for (const auto& bar : bars()) {
        if (bar.index < firstIndex || bar.index > lastIndex) continue;
        outMin = std::min(outMin, bar.value);
        outMax = std::max(outMax, bar.value);
    }
    const double extent = std::max(std::abs(outMin), std::abs(outMax));
    const double pad = extent > 0.0 ? extent * 0.05 : 1.0;
    outMin -= pad;
    outMax += pad;
}

} // namespace vc
