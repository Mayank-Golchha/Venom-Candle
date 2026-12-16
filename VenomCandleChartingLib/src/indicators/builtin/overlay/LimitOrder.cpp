#include "indicators/builtin/overlay/LimitOrder.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <utility>

#include "data/CandleSeries.h"

namespace vc {

LimitOrder::LimitOrder()
{
    addIntParam("Profile width (px)", &m_widthPixels, 30, 600);
    addFloatParam("Price resolution", &m_resolution, 0.0001f, 1000.0f, "%.4f");
    addBoolParam("Snap left", &m_snapLeft);
    addColorParam("Bid depth", &m_bidColor);
    addColorParam("Ask depth", &m_askColor);
}

void LimitOrder::invalidate() noexcept
{
    OverlayIndicator::invalidate();
    m_forceRebuild = true;
}

void LimitOrder::updateVisibleRange(const CandleSeries& series, const FootprintView& footprints,
                                    const MarketDepthView& depth, std::size_t first,
                                    std::size_t last)
{
    (void)footprints;
    const double resolution = std::max<double>(m_resolution, 1e-9);
    if (!m_forceRebuild && m_cachedDepthRevision == depth.revision()
        && m_cachedSeriesRevision == series.revision() && m_cachedFirst == first
        && m_cachedLast == last && m_cachedResolution == m_resolution) return;

    m_pendingLevels.clear();
    if (series.empty() || depth.levels().empty() || first >= series.size()) {
        m_hasPendingLevels = true;
        m_cachedDepthRevision = depth.revision();
        m_cachedSeriesRevision = series.revision();
        m_cachedFirst = first;
        m_cachedLast = last;
        m_cachedResolution = m_resolution;
        m_forceRebuild = false;
        return;
    }

    last = std::min(last, series.size() - 1);
    if (last < first) last = first;
    double visibleLow = series[first].low;
    double visibleHigh = series[first].high;
    for (std::size_t i = first + 1; i <= last; ++i) {
        visibleLow = std::min(visibleLow, series[i].low);
        visibleHigh = std::max(visibleHigh, series[i].high);
    }

    std::map<std::int64_t, double> bins;
    for (const auto& level : depth.levels()) {
        if (level.price < visibleLow || level.price > visibleHigh) continue;
        const auto bin = static_cast<std::int64_t>(std::floor(level.price / resolution));
        bins[bin] += level.bidSize - level.askSize;
    }
    m_pendingLevels.reserve(bins.size());
    for (const auto& [bin, bidAskDifference] : bins) {
        if (std::abs(bidAskDifference) < 1e-10) continue;
        const double low = static_cast<double>(bin) * resolution;
        m_pendingLevels.push_back({low, low + resolution, bidAskDifference});
    }
    m_hasPendingLevels = true;
    m_cachedDepthRevision = depth.revision();
    m_cachedSeriesRevision = series.revision();
    m_cachedFirst = first;
    m_cachedLast = last;
    m_cachedResolution = m_resolution;
    m_forceRebuild = false;
}

void LimitOrder::commitVisibleRange()
{
    if (!m_hasPendingLevels) return;
    m_levels = std::move(m_pendingLevels);
    m_pendingLevels.clear();
    m_hasPendingLevels = false;
}

} // namespace vc
