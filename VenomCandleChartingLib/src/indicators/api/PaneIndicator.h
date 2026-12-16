#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <string>
#include <vector>

#include "indicators/api/Indicator.h"
#include "indicators/api/IndicatorTypes.h"
#include "data/OptionGreeks.h"
#include "data/Tick.h"

namespace vc {

class CandleSeries;

// Base class for indicators rendered in their own pane (RSI, MACD, Volume…).
// Same double-buffer thread-safety as OverlayIndicator.
class PaneIndicator : public Indicator {
public:
    ~PaneIndicator() override = default;

    [[nodiscard]] IndicatorKind kind() const noexcept final { return IndicatorKind::Pane; }

    void update(const CandleSeries& series);
    void update(const CandleSeries& series, const FootprintView& footprints);
    void update(const CandleSeries& series, const FootprintView& footprints, const OptionGreeksView& greeks);
    void update(const CandleSeries& series, const FootprintView& footprints,
                const OptionGreeksView& greeks, const TickView& ticks);
    [[nodiscard]] virtual bool usesOptionGreeks() const noexcept { return false; }
    [[nodiscard]] virtual bool usesTicks() const noexcept { return false; }
    void commitPending();

    // Force a full recompute on the next update() call (use after param change).
    void invalidate() noexcept override;

    [[nodiscard]] std::span<const IndicatorLine> lines() const noexcept { return m_committedLines; }
    [[nodiscard]] std::span<const IndicatorBand> bands() const noexcept { return m_committedBands; }
    [[nodiscard]] std::span<const IndicatorBar>  bars()  const noexcept { return m_committedBars;  }
    [[nodiscard]] std::span<const IndicatorCandle> candles() const noexcept { return m_committedCandles; }

    // Returns a short label shown in the pane legend, e.g. "RSI(14): 54.32".
    [[nodiscard]] virtual std::string legendLabel(const CandleSeries& series) const;

    // The color used for the legend swatch (defaults to first line/bar).
    [[nodiscard]] virtual Color legendColor() const;

    // Compute the value range of committed data for Y-axis scaling.
    virtual void computeValueRange(double& outMin, double& outMax) const = 0;

    // Compute a viewport-specific range when an indicator supports zooming to
    // its visible samples. The default preserves indicators with fixed ranges.
    virtual void computeVisibleValueRange(std::size_t firstIndex, std::size_t lastIndex,
                                          double& outMin, double& outMax) const
    {
        (void)firstIndex;
        (void)lastIndex;
        computeValueRange(outMin, outMax);
    }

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

    std::vector<IndicatorLine> m_pendingLines;
    std::vector<IndicatorBand> m_pendingBands;
    std::vector<IndicatorBar>  m_pendingBars;
    std::vector<IndicatorCandle> m_pendingCandles;

private:
    std::vector<IndicatorLine> m_committedLines;
    std::vector<IndicatorBand> m_committedBands;
    std::vector<IndicatorBar>  m_committedBars;
    std::vector<IndicatorCandle> m_committedCandles;

    std::mutex        m_swapMutex;
    std::atomic<bool> m_hasPending{false};
    std::atomic<bool> m_invalidated{false};
    std::uint64_t     m_lastRevision = 0;
    std::size_t       m_lastSize     = 0;
    std::uint64_t     m_lastFootprintRevision = 0;
    std::uint64_t     m_lastGreeksRevision = 0;
};

} // namespace vc
