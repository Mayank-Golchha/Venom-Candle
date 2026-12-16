#include "indicators/api/PaneIndicator.h"

#include <cstdio>

#include "data/CandleSeries.h"

namespace vc {

void PaneIndicator::invalidate() noexcept
{
    m_invalidated.store(true, std::memory_order_release);
}

void PaneIndicator::update(const CandleSeries& series)
{
    update(series, FootprintView{});
}

void PaneIndicator::update(const CandleSeries& series, const FootprintView& footprints)
{
    update(series, footprints, OptionGreeksView{});
}

void PaneIndicator::update(const CandleSeries& series, const FootprintView& footprints, const OptionGreeksView& greeks)
{
    update(series, footprints, greeks, TickView{});
}

void PaneIndicator::update(const CandleSeries& series, const FootprintView& footprints,
                           const OptionGreeksView& greeks, const TickView& ticks)
{
    const bool ticksChanged = usesTicks() && !ticks.empty();
    if (ticksChanged) onTicks(series, ticks.ticks());
    const bool forceAll = m_invalidated.exchange(false, std::memory_order_acq_rel);
    const std::uint64_t rev  = series.revision();
    const std::size_t   sz   = series.size();
    const bool          same = (rev == m_lastRevision);
    const bool footprintChanged = usesFootprints() && footprints.revision() != m_lastFootprintRevision;
    const bool greeksChanged = usesOptionGreeks() && greeks.revision() != m_lastGreeksRevision;

    if (!forceAll && same && sz == m_lastSize && !footprintChanged && !greeksChanged && !ticksChanged) {
        return;
    }

    m_pendingLines.clear();
    m_pendingBands.clear();
    m_pendingBars.clear();
    m_pendingCandles.clear();

    if (!forceAll && same && sz == m_lastSize && !footprintChanged && !greeksChanged && ticksChanged) {
        computeTickUpdate(series);
    } else if (forceAll || !same || sz < m_lastSize || footprintChanged || greeksChanged) {
        computeAll(series, footprints, greeks);
    } else {
        if (!computeIncremental(series, footprints, greeks, m_lastSize)) {
            computeAll(series, footprints, greeks);
        }
    }

    m_lastRevision = rev;
    m_lastSize     = sz;
    m_lastFootprintRevision = footprints.revision();
    m_lastGreeksRevision = greeks.revision();
    m_hasPending.store(true, std::memory_order_release);
}

void PaneIndicator::commitPending()
{
    if (!m_hasPending.load(std::memory_order_acquire)) {
        return;
    }
    std::lock_guard<std::mutex> lock(m_swapMutex);
    m_committedLines = std::move(m_pendingLines);
    m_committedBands = std::move(m_pendingBands);
    m_committedBars  = std::move(m_pendingBars);
    m_committedCandles = std::move(m_pendingCandles);
    m_pendingLines.clear();
    m_pendingBands.clear();
    m_pendingBars.clear();
    m_pendingCandles.clear();
    m_hasPending.store(false, std::memory_order_release);
}

std::string PaneIndicator::legendLabel(const CandleSeries& /*series*/) const
{
    std::string label(name());

    double lastValue = 0.0;
    bool   hasValue  = false;
    if (!m_committedLines.empty() && !m_committedLines.front().points.empty()) {
        lastValue = m_committedLines.front().points.back().value;
        hasValue  = true;
    } else if (!m_committedBars.empty()) {
        lastValue = m_committedBars.back().value;
        hasValue  = true;
    }

    if (hasValue) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), ": %.2f", lastValue);
        label += buf;
    }
    return label;
}

Color PaneIndicator::legendColor() const
{
    if (!m_committedLines.empty()) {
        return m_committedLines.front().color;
    }
    if (!m_committedBars.empty()) {
        return m_committedBars.front().color;
    }
    return Color{0.8f, 0.8f, 0.8f, 1.0f};
}

} // namespace vc
