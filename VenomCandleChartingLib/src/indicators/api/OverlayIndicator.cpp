#include "indicators/api/OverlayIndicator.h"

#include "data/CandleSeries.h"

namespace vc {

void OverlayIndicator::invalidate() noexcept
{
    m_invalidated.store(true, std::memory_order_release);
}

void OverlayIndicator::update(const CandleSeries& series)
{
    update(series, FootprintView{});
}

void OverlayIndicator::update(const CandleSeries& series, const FootprintView& footprints)
{
    update(series, footprints, OptionGreeksView{});
}

void OverlayIndicator::update(const CandleSeries& series, const FootprintView& footprints, const OptionGreeksView& greeks)
{
    update(series, footprints, greeks, MarketDepthView{});
}

void OverlayIndicator::update(const CandleSeries& series, const FootprintView& footprints,
                              const OptionGreeksView& greeks, const MarketDepthView& depth)
{
    update(series, footprints, greeks, depth, TickView{});
}

void OverlayIndicator::update(const CandleSeries& series, const FootprintView& footprints,
                              const OptionGreeksView& greeks, const MarketDepthView& depth,
                              const TickView& ticks)
{
    const bool ticksChanged = usesTicks() && !ticks.empty();
    if (ticksChanged) onTicks(series, ticks.ticks());
    const bool forceAll = m_invalidated.exchange(false, std::memory_order_acq_rel);
    const std::uint64_t rev  = series.revision();
    const std::size_t   sz   = series.size();
    const bool          same = (rev == m_lastRevision);
    const bool footprintChanged = usesFootprints() && footprints.revision() != m_lastFootprintRevision;
    const bool greeksChanged = usesOptionGreeks() && greeks.revision() != m_lastGreeksRevision;
    const bool depthChanged = usesMarketDepth() && depth.revision() != m_lastDepthRevision;

    if (!forceAll && same && sz == m_lastSize && !footprintChanged && !greeksChanged && !depthChanged && !ticksChanged) {
        return;  // nothing changed
    }

    m_pendingLines.clear();
    m_pendingBands.clear();
    m_pendingMarkers.clear();

    if (!forceAll && same && sz == m_lastSize && !footprintChanged && !greeksChanged && !depthChanged && ticksChanged) {
        computeTickUpdate(series);
    } else if (forceAll || !same || sz < m_lastSize || footprintChanged || greeksChanged || depthChanged) {
        computeAll(series, footprints, greeks, depth);
    } else {
        if (!computeIncremental(series, footprints, greeks, depth, m_lastSize)) {
            computeAll(series, footprints, greeks, depth);
        }
    }

    m_lastRevision = rev;
    m_lastSize     = sz;
    m_lastFootprintRevision = footprints.revision();
    m_lastGreeksRevision = greeks.revision();
    m_lastDepthRevision = depth.revision();
    m_hasPending.store(true, std::memory_order_release);
}

void OverlayIndicator::commitPending()
{
    if (!m_hasPending.load(std::memory_order_acquire)) {
        return;
    }
    std::lock_guard<std::mutex> lock(m_swapMutex);
    m_committedLines = std::move(m_pendingLines);
    m_committedBands = std::move(m_pendingBands);
    m_committedMarkers = std::move(m_pendingMarkers);
    if (m_hasPendingStatusBadge) {
        m_committedStatusBadge = std::move(m_pendingStatusBadge);
        m_pendingStatusBadge.reset();
        m_hasPendingStatusBadge = false;
    }
    m_pendingLines.clear();
    m_pendingBands.clear();
    m_pendingMarkers.clear();
    m_hasPending.store(false, std::memory_order_release);
}

std::string OverlayIndicator::legendLabel(const CandleSeries& /*series*/) const
{
    // Default: show name + last committed value of the first line.
    std::string label(name());
    if (!m_committedLines.empty() && !m_committedLines[0].points.empty()) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), ": %.2f",
                      m_committedLines[0].points.back().value);
        label += buf;
    }
    return label;
}

Color OverlayIndicator::legendColor() const
{
    if (!m_committedLines.empty()) {
        return m_committedLines[0].color;
    }
    if (!m_committedBands.empty()) {
        return m_committedBands[0].upperColor;
    }
    return Color{0.8f, 0.8f, 0.8f, 1.0f};
}

} // namespace vc
