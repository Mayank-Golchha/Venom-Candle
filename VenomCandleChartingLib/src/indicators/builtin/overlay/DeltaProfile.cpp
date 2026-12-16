#include "indicators/builtin/overlay/DeltaProfile.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "data/CandleSeries.h"

namespace vc {
namespace {

std::map<std::int64_t, double> candleDeltaBins(const Candle& candle,
                                                const FootprintView& footprints,
                                                double resolution)
{
    std::map<std::int64_t, double> bins;
    const FootprintLevels* levels = footprints.forCandle(candle.openTime);
    if (levels != nullptr && !levels->empty()) {
        for (const FootprintLevel& level : *levels) {
            const double price = (level.lowPrice() + level.highPrice()) * 0.5;
            const double delta = level.delta();
            if (!std::isfinite(price) || !std::isfinite(delta)) continue;
            const auto index = static_cast<std::int64_t>(std::floor(price / resolution));
            bins[index] += delta;
        }
        return bins;
    }

    if (!std::isfinite(candle.low) || !std::isfinite(candle.high)
        || !std::isfinite(candle.volume) || candle.volume <= 0.0) return bins;
    const auto lowIndex = static_cast<std::int64_t>(std::floor(candle.low / resolution));
    const auto highIndex = static_cast<std::int64_t>(std::floor(candle.high / resolution));
    const std::int64_t count = std::max<std::int64_t>(1, highIndex - lowIndex + 1);
    // Candle-only fallback: signed total volume by close direction. This is an
    // estimate; trade-side footprint rows above are used whenever available.
    const double signedVolume = candle.close >= candle.open ? candle.volume : -candle.volume;
    const double perLevel = signedVolume / static_cast<double>(count);
    for (std::int64_t i = lowIndex; i <= highIndex; ++i) bins[i] += perLevel;
    return bins;
}

} // namespace

DeltaProfile::DeltaProfile()
{
    addIntParam("Profile width (px)", &m_widthPixels, 30, 600);
    addFloatParam("Price resolution", &m_resolution, 0.0001f, 1000.0f, "%.4f");
    addBoolParam("Snap left", &m_snapLeft);
    addColorParam("Positive delta", &m_positiveColor);
    addColorParam("Negative delta", &m_negativeColor);
}

void DeltaProfile::invalidate() noexcept
{
    OverlayIndicator::invalidate();
    m_forceRebuild = true;
}

void DeltaProfile::updateVisibleRange(const CandleSeries& series,
                                      const FootprintView& footprints,
                                      std::size_t first, std::size_t last)
{
    if (series.empty() || first >= series.size()) {
        m_pendingLevels.clear();
        m_hasPendingLevels = true;
        m_cachedFirst = m_cachedLast = 0;
        m_cachedSeriesSize = 0;
        m_cachedSeriesRevision = series.revision();
        m_cachedFootprintRevision = footprints.revision();
        m_forceRebuild = false;
        return;
    }
    last = std::min(last, series.size() - 1);
    if (last < first) last = first;
    const double resolution = std::max<double>(m_resolution, 1e-9);
    const TimestampNs firstTime = series[first].openTime;
    const TimestampNs lastTime = series[last].openTime;

    const bool sameWindow = first == m_cachedFirst && last == m_cachedLast
        && firstTime == m_cachedFirstTime && lastTime == m_cachedLastTime
        && series.size() == m_cachedSeriesSize && resolution == m_cachedResolution;
    if (!m_forceRebuild && sameWindow
        && footprints.revision() == m_cachedFootprintRevision
        && series.revision() == m_cachedSeriesRevision) return;

    const bool canPatchLiveCandle = !m_forceRebuild && sameWindow
        && footprints.revision() == m_cachedFootprintRevision
        && series.revision() != m_cachedSeriesRevision
        && last + 1 == series.size();
    if (canPatchLiveCandle) {
        for (const auto& [index, delta] : m_lastContribution) {
            auto found = m_binsCache.find(index);
            if (found == m_binsCache.end()) continue;
            found->second -= delta;
            if (std::abs(found->second) < 1e-10) m_binsCache.erase(found);
        }
        m_lastContribution = candleDeltaBins(series[last], footprints, m_effectiveResolution);
        for (const auto& [index, delta] : m_lastContribution) m_binsCache[index] += delta;
        m_pendingLevels.clear();
        m_pendingLevels.reserve(m_binsCache.size());
        for (const auto& [index, delta] : m_binsCache) {
            if (std::abs(delta) < 1e-10) continue;
            const double low = static_cast<double>(index) * m_effectiveResolution;
            m_pendingLevels.push_back({low, low + m_effectiveResolution, delta});
        }
        m_hasPendingLevels = true;
        m_cachedSeriesRevision = series.revision();
        return;
    }

    rebuild(series, footprints, first, last, resolution);
}

void DeltaProfile::rebuild(const CandleSeries& series, const FootprintView& footprints,
                           std::size_t first, std::size_t last, double resolution)
{
    double lowPrice = std::numeric_limits<double>::max();
    double highPrice = std::numeric_limits<double>::lowest();
    for (std::size_t i = first; i <= last; ++i) {
        lowPrice = std::min(lowPrice, series[i].low);
        highPrice = std::max(highPrice, series[i].high);
    }
    // Bound the working set for extreme price spans while retaining the
    // configured resolution whenever it remains practical.
    const double span = std::max(0.0, highPrice - lowPrice);
    const double effectiveResolution = std::max(resolution, span / 12000.0);
    m_binsCache.clear();
    m_lastContribution.clear();
    for (std::size_t i = first; i <= last; ++i) {
        auto contribution = candleDeltaBins(series[i], footprints, effectiveResolution);
        for (const auto& [index, delta] : contribution) m_binsCache[index] += delta;
        if (i == last && i + 1 == series.size()) m_lastContribution = std::move(contribution);
    }

    m_pendingLevels.clear();
    m_pendingLevels.reserve(m_binsCache.size());
    for (const auto& [index, delta] : m_binsCache) {
        if (std::abs(delta) < 1e-10) continue;
        const double low = static_cast<double>(index) * effectiveResolution;
        m_pendingLevels.push_back({low, low + effectiveResolution, delta});
    }
    m_hasPendingLevels = true;
    m_cachedFirst = first;
    m_cachedLast = last;
    m_cachedFirstTime = series[first].openTime;
    m_cachedLastTime = series[last].openTime;
    m_cachedSeriesSize = series.size();
    m_cachedSeriesRevision = series.revision();
    m_cachedFootprintRevision = footprints.revision();
    m_cachedResolution = resolution;
    m_effectiveResolution = effectiveResolution;
    m_forceRebuild = false;
}

void DeltaProfile::commitVisibleRange()
{
    if (!m_hasPendingLevels) return;
    m_levels = std::move(m_pendingLevels);
    m_pendingLevels.clear();
    m_hasPendingLevels = false;
}

} // namespace vc
