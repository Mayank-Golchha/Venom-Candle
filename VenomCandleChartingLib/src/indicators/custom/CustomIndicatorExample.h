#pragma once

// ============================================================
//  Custom Indicator Example
//  How to create your own overlay indicator for VenomCandle.
// ============================================================
//
//  1. Derive from OverlayIndicator (overlay on the main chart)
//     or PaneIndicator (separate panel below the chart).
//  2. Override name(), computeAll(), and computeIncremental().
//  3. Write results into m_pendingLines / m_pendingBands (OverlayIndicator)
//     or m_pendingLines / m_pendingBands / m_pendingBars (PaneIndicator).
//  4. Register with the chart:
//       chart.addOverlay<MyOverlay>(/* constructor args */);
//       auto& pane = chart.createPane("MyPane");
//       pane.addIndicator<MyPaneIndicator>(/* args */);
//
//  computeIncremental() receives the index of the first NEW candle.
//  Return false to fall back to computeAll().
//  Footprint-aware indicators override usesFootprints() and compute overloads
//  taking FootprintView. Use forCandle(candle.openTime) to inspect bid/ask
//  rows; each FootprintLevel exposes total(), delta(), lowPrice(), and highPrice().
//
//  Settings: register editable values from the constructor with
//  addIntParam / addFloatParam / addDoubleParam / addBoolParam / addColorParam.
//  The final `showInSettings` argument is the opt-in flag: parameters with it
//  set to true appear automatically in the indicator's ⚙ settings popup.
//
//  Thread-safety: write only to m_pending* buffers in compute*().
//  The base class handles double-buffering automatically.
// ============================================================

#include "indicators/api/OverlayIndicator.h"
#include "indicators/api/PaneIndicator.h"
#include "data/CandleSeries.h"
#include "data/Footprint.h"

#include <algorithm>
#include <utility>

namespace vc {

// A trivial highest-high channel — demonstrates a band indicator.
class HighestHighChannel : public OverlayIndicator {
public:
    explicit HighestHighChannel(int period = 20,
                                Color fillColor = {1.0f, 0.8f, 0.2f, 0.08f})
        : m_period(period), m_fillColor(fillColor)
    {
        // Exposed in the settings popup because showInSettings defaults to true.
        addIntParam("Length", &m_period, 1, 500);
        addColorParam("Fill color", &m_fillColor);
    }

    [[nodiscard]] std::string_view name() const noexcept override
    {
        return "HighestHighChannel";
    }

protected:
    void computeAll(const CandleSeries& series) override
    {
        m_pendingBands.clear();
        const std::size_t sz = series.size();
        const std::size_t p  = static_cast<std::size_t>(m_period);
        if (sz < p) return;

        IndicatorBand band;
        band.fillColor  = m_fillColor;
        band.upperColor = {1.0f, 0.8f, 0.2f, 0.9f};
        band.lowerColor = {1.0f, 0.8f, 0.2f, 0.5f};
        band.upper.reserve(sz - p + 1);
        band.lower.reserve(sz - p + 1);

        for (std::size_t i = p - 1; i < sz; ++i) {
            double hi = series[i].high;
            double lo = series[i].low;
            for (std::size_t j = i - p + 1; j < i; ++j) {
                hi = std::max(hi, series[j].high);
                lo = std::min(lo, series[j].low);
            }
            band.upper.push_back({i, hi});
            band.lower.push_back({i, lo});
        }
        m_pendingBands.push_back(std::move(band));
    }

    bool computeIncremental(const CandleSeries& series, std::size_t /*from*/) override
    {
        computeAll(series);
        return true;
    }

private:
    int   m_period;
    Color m_fillColor;
};

// Example footprint-aware pane indicator. It can be registered like any
// other PaneIndicator; the read-only view supplies rows indexed by candle time.
class FootprintDeltaExample : public PaneIndicator {
public:
    [[nodiscard]] std::string_view name() const noexcept override { return "Footprint Delta"; }
    [[nodiscard]] bool usesFootprints() const noexcept override { return true; }

    void computeAll(const CandleSeries& series, const FootprintView& footprints) override
    {
        m_pendingLines.clear();
        IndicatorLine delta;
        delta.label = "Delta";
        delta.color = {0.35f, 0.78f, 0.92f, 1.0f};
        delta.points.reserve(series.size());
        for (std::size_t i = 0; i < series.size(); ++i) {
            double value = 0.0;
            if (const FootprintLevels* levels = footprints.forCandle(series[i].openTime))
                for (const FootprintLevel& level : *levels) value += level.delta();
            delta.points.push_back({i, value});
        }
        m_pendingLines.push_back(std::move(delta));
    }

    void computeValueRange(double& outMin, double& outMax) const override
    {
        outMin = 0.0;
        outMax = 0.0;
        for (const IndicatorLine& line : lines())
            for (const IndicatorPoint& point : line.points) {
                outMin = std::min(outMin, point.value);
                outMax = std::max(outMax, point.value);
            }
        if (outMin == outMax) { outMin -= 1.0; outMax += 1.0; }
    }
};

} // namespace vc
