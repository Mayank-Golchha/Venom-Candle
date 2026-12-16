#include "indicators/builtin/pane/VolumePane.h"

#include <algorithm>
#include <limits>

#include "data/CandleSeries.h"

namespace vc {

VolumePane::VolumePane(Color bullColor, Color bearColor)
    : m_bullColor(bullColor)
    , m_bearColor(bearColor)
{
    addColorParam("Bull color", &m_bullColor);
    addColorParam("Bear color", &m_bearColor);
}

void VolumePane::computeAll(const CandleSeries& series)
{
    m_pendingBars.clear();
    m_pendingBars.reserve(series.size());
    for (std::size_t i = 0; i < series.size(); ++i) {
        const auto& c = series[i];
        m_pendingBars.push_back({i, c.volume,
            c.bullish() ? m_bullColor : m_bearColor});
    }
}

bool VolumePane::computeIncremental(const CandleSeries& series, std::size_t from)
{
    // The last bar may have been updated (live tick), so extend from from-1.
    const std::size_t start = from > 0 ? from - 1 : 0;
    // Replace the tail.
    m_pendingBars.resize(start);
    for (std::size_t i = start; i < series.size(); ++i) {
        const auto& c = series[i];
        m_pendingBars.push_back({i, c.volume,
            c.bullish() ? m_bullColor : m_bearColor});
    }
    return true;
}

void VolumePane::computeValueRange(double& outMin, double& outMax) const
{
    outMin = 0.0;
    outMax = 1.0;
    for (const auto& b : bars()) {
        outMax = std::max(outMax, b.value);
    }
    outMax *= 1.05;
}

void VolumePane::computeVisibleValueRange(std::size_t firstIndex, std::size_t lastIndex,
                                          double& outMin, double& outMax) const
{
    outMin = 0.0;
    outMax = 0.0;
    for (const auto& bar : bars()) {
        if (bar.index >= firstIndex && bar.index <= lastIndex)
            outMax = std::max(outMax, bar.value);
    }
    if (outMax <= 0.0) outMax = 1.0;
    else outMax *= 1.05;
}

} // namespace vc
