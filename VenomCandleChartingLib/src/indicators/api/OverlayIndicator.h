#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "indicators/api/Indicator.h"
#include "indicators/api/IndicatorTypes.h"
#include "data/OptionGreeks.h"
#include "data/MarketDepth.h"
#include "data/OptionChain.h"
#include "data/Tick.h"

struct ImDrawList;

namespace vc {

class CandleSeries;

// Base class for indicators that draw directly on the main candlestick chart.
//
// Thread-safety contract:
//   • computeAll / computeIncremental run on a worker thread → write m_pending*
//   • commitPending() runs on the render thread → swaps pending → committed
//   • lines() / bands() are render-thread-only reads
class OverlayIndicator : public Indicator {
public:
    ~OverlayIndicator() override = default;

    [[nodiscard]] IndicatorKind kind() const noexcept final { return IndicatorKind::Overlay; }

    // Worker thread: run (incremental) computation.
    void update(const CandleSeries& series);
    void update(const CandleSeries& series, const FootprintView& footprints);
    void update(const CandleSeries& series, const FootprintView& footprints, const OptionGreeksView& greeks);
    void update(const CandleSeries& series, const FootprintView& footprints,
                const OptionGreeksView& greeks, const MarketDepthView& depth);
    void update(const CandleSeries& series, const FootprintView& footprints,
                const OptionGreeksView& greeks, const MarketDepthView& depth,
                const TickView& ticks);
    [[nodiscard]] virtual bool usesOptionGreeks() const noexcept { return false; }
    [[nodiscard]] virtual bool usesTicks() const noexcept { return false; }
    [[nodiscard]] virtual bool usesOptionChain() const noexcept { return false; }
    // Seed a newly added tick-driven overlay from the chart's retained history.
    void seedHistoricalTicks(const CandleSeries& series, std::span<const Tick> ticks)
    { onTicks(series, ticks); }
    virtual void updateOptionChain(const CandleSeries& series, const OptionChain& chain,
                                   std::string_view underlying, TimestampNs now)
    { (void)series; (void)chain; (void)underlying; (void)now; }

    // Worker thread: update outputs that depend on the current chart window.
    // The bounds are inclusive base-candle indices.
    virtual void updateVisibleRange(const CandleSeries& series, const FootprintView& footprints,
                                    std::size_t first, std::size_t last)
    { (void)series; (void)footprints; (void)first; (void)last; }
    virtual void updateVisibleRange(const CandleSeries& series, const FootprintView& footprints,
                                    const MarketDepthView& depth, std::size_t first, std::size_t last)
    { (void)depth; updateVisibleRange(series, footprints, first, last); }

    // Render thread: swap pending → committed.
    void commitPending();
    virtual void commitVisibleRange() {}

    // Force a full recompute on the next update() call (use after param change).
    void invalidate() noexcept override;

    // Render-thread readers.
    [[nodiscard]] std::span<const IndicatorLine> lines() const noexcept { return m_committedLines; }
    [[nodiscard]] std::span<const IndicatorBand> bands() const noexcept { return m_committedBands; }
    [[nodiscard]] std::span<const IndicatorMarker> markers() const noexcept { return m_committedMarkers; }
    [[nodiscard]] const std::optional<OverlayStatusBadge>& statusBadge() const noexcept { return m_committedStatusBadge; }

    // Returns a short label shown in the legend, e.g. "EMA(20): 123.45".
    // Called from the render thread after commitPending().
    [[nodiscard]] virtual std::string legendLabel(const CandleSeries& series) const;

    // The line color used in the legend swatch (defaults to first line color).
    [[nodiscard]] virtual Color legendColor() const;

protected:
    // Called once for each immutable tick batch, on the indicator worker.
    virtual void onTicks(const CandleSeries& series, std::span<const Tick> ticks)
    { (void)series; (void)ticks; }
    virtual bool computeTickUpdate(const CandleSeries& series)
    { computeAll(series); return true; }
    virtual void computeAll(const CandleSeries& series) { (void)series; }
    virtual bool computeIncremental(const CandleSeries& series, std::size_t fromIndex)
    { (void)series; (void)fromIndex; return false; }
    virtual void computeAll(const CandleSeries& series, const FootprintView& footprints)
    { (void)footprints; computeAll(series); }
    virtual bool computeIncremental(const CandleSeries& series, const FootprintView& footprints,
                                    std::size_t fromIndex)
    { (void)footprints; return computeIncremental(series, fromIndex); }
    virtual void computeAll(const CandleSeries& series, const FootprintView& footprints, const OptionGreeksView& greeks)
    { (void)greeks; computeAll(series, footprints); }
    virtual bool computeIncremental(const CandleSeries& series, const FootprintView& footprints,
                                    const OptionGreeksView& greeks, std::size_t fromIndex)
    { (void)greeks; return computeIncremental(series, footprints, fromIndex); }
    virtual void computeAll(const CandleSeries& series, const FootprintView& footprints,
                            const OptionGreeksView& greeks, const MarketDepthView& depth)
    { (void)depth; computeAll(series, footprints, greeks); }
    virtual bool computeIncremental(const CandleSeries& series, const FootprintView& footprints,
                                    const OptionGreeksView& greeks, const MarketDepthView& depth,
                                    std::size_t fromIndex)
    { (void)depth; return computeIncremental(series, footprints, greeks, fromIndex); }

    std::vector<IndicatorLine> m_pendingLines;
    std::vector<IndicatorBand> m_pendingBands;
    std::vector<IndicatorMarker> m_pendingMarkers;
    void setPendingStatusBadge(OverlayStatusBadge badge) {
        m_pendingStatusBadge = std::move(badge);
        m_hasPendingStatusBadge = true;
    }

private:
    std::vector<IndicatorLine> m_committedLines;
    std::vector<IndicatorBand> m_committedBands;
    std::vector<IndicatorMarker> m_committedMarkers;
    std::optional<OverlayStatusBadge> m_pendingStatusBadge;
    std::optional<OverlayStatusBadge> m_committedStatusBadge;
    bool m_hasPendingStatusBadge = false;

    std::mutex            m_swapMutex;
    std::atomic<bool>     m_hasPending{false};
    std::atomic<bool>     m_invalidated{false};
    std::uint64_t         m_lastRevision  = 0;
    std::size_t           m_lastSize      = 0;
    std::uint64_t         m_lastFootprintRevision = 0;
    std::uint64_t         m_lastGreeksRevision = 0;
    std::uint64_t         m_lastDepthRevision = 0;
};

} // namespace vc
