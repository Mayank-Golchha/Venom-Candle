#include "indicators/builtin/pane/MACD.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "data/CandleSeries.h"

namespace vc {

MACD::MACD(int fast, int slow, int signal,
           Color macdColor, Color signalColor,
           Color histPos, Color histNeg)
    : m_fast(fast)
    , m_slow(slow)
    , m_signal(signal)
    , m_macdColor(macdColor)
    , m_signalColor(signalColor)
    , m_histPos(histPos)
    , m_histNeg(histNeg)
{
    onSettingsChanged();
    addIntParam("Fast length",   &m_fast,   1, 200);
    addIntParam("Slow length",   &m_slow,   2, 500);
    addIntParam("Signal length", &m_signal, 1, 200);
    addColorParam("MACD line",    &m_macdColor);
    addColorParam("Signal line",  &m_signalColor);
    addColorParam("Histogram up", &m_histPos);
    addColorParam("Histogram down", &m_histNeg);
}

void MACD::onSettingsChanged()
{
    m_fast = std::clamp(m_fast, 1, 499);
    m_slow = std::clamp(m_slow, m_fast + 1, 500);
    m_signal = std::clamp(m_signal, 1, 200);
}

static std::vector<double> buildEMA(const CandleSeries& series, int period)
{
    const std::size_t sz  = series.size();
    const std::size_t p   = static_cast<std::size_t>(period);
    std::vector<double>  out(sz, 0.0);
    if (sz < p) return out;

    double k   = 2.0 / (static_cast<double>(period) + 1.0);
    double ema = 0.0;
    for (std::size_t i = 0; i < p; ++i) {
        ema += series[i].close;
    }
    ema /= static_cast<double>(period);
    out[p - 1] = ema;
    for (std::size_t i = p; i < sz; ++i) {
        ema = series[i].close * k + ema * (1.0 - k);
        out[i] = ema;
    }
    return out;
}

void MACD::computeAll(const CandleSeries& series)
{
    m_pendingLines.clear();
    m_pendingBars.clear();

    const std::size_t sz   = series.size();
    const std::size_t slow = static_cast<std::size_t>(m_slow);
    const std::size_t sig  = static_cast<std::size_t>(m_signal);
    if (sz < slow + sig) {
        return;
    }

    const auto emaFast = buildEMA(series, m_fast);
    const auto emaSlow = buildEMA(series, m_slow);

    // MACD line: valid from (slow-1) onwards.
    std::vector<double> macdVals(sz, 0.0);
    IndicatorLine macdLine;
    macdLine.color     = m_macdColor;
    macdLine.lineWidth = 1.5f;
    macdLine.label     = "MACD";
    macdLine.points.reserve(sz - slow + 1);
    for (std::size_t i = slow - 1; i < sz; ++i) {
        macdVals[i] = emaFast[i] - emaSlow[i];
        macdLine.points.push_back({i, macdVals[i]});
    }

    // Signal line: EMA(signal) of the MACD values.
    const double k = 2.0 / (static_cast<double>(m_signal) + 1.0);
    double sigEma  = 0.0;
    for (std::size_t i = slow - 1; i < slow - 1 + sig; ++i) {
        sigEma += macdVals[i];
    }
    sigEma /= static_cast<double>(m_signal);
    const std::size_t sigStart = slow - 1 + sig - 1;

    IndicatorLine sigLine;
    sigLine.color     = m_signalColor;
    sigLine.lineWidth = 1.2f;
    sigLine.label     = "Signal";
    sigLine.points.reserve(sz - sigStart);
    sigLine.points.push_back({sigStart, sigEma});

    for (std::size_t i = sigStart + 1; i < sz; ++i) {
        sigEma = macdVals[i] * k + sigEma * (1.0 - k);
        sigLine.points.push_back({i, sigEma});
    }

    // Histogram bars.
    m_pendingBars.reserve(sigLine.points.size());
    for (const auto& pt : sigLine.points) {
        const double histVal = macdVals[pt.index] - pt.value;
        IndicatorBar bar;
        bar.index = pt.index;
        bar.value = histVal;
        bar.color = histVal >= 0.0 ? m_histPos : m_histNeg;
        m_pendingBars.push_back(bar);
    }

    m_pendingLines.push_back(std::move(macdLine));
    m_pendingLines.push_back(std::move(sigLine));
}

bool MACD::computeIncremental(const CandleSeries& series, std::size_t /*from*/)
{
    computeAll(series);
    return true;
}

void MACD::computeValueRange(double& outMin, double& outMax) const
{
    outMin =  std::numeric_limits<double>::max();
    outMax = -std::numeric_limits<double>::max();
    const bool hasBars  = !bars().empty();
    const bool hasLines = !lines().empty();
    if (!hasBars && !hasLines) {
        outMin = -1.0; outMax = 1.0; return;
    }
    for (const auto& l : lines()) {
        for (const auto& p : l.points) {
            outMin = std::min(outMin, p.value);
            outMax = std::max(outMax, p.value);
        }
    }
    for (const auto& b : bars()) {
        outMin = std::min(outMin, b.value);
        outMax = std::max(outMax, b.value);
    }
    if (outMin > outMax) { outMin = -1.0; outMax = 1.0; }
    // Symmetric around zero looks better for MACD.
    const double ext = std::max(std::abs(outMin), std::abs(outMax)) * 1.1;
    outMin = -ext;
    outMax =  ext;
}

void MACD::computeVisibleValueRange(std::size_t firstIndex, std::size_t lastIndex,
                                    double& outMin, double& outMax) const
{
    outMin = std::numeric_limits<double>::max();
    outMax = -std::numeric_limits<double>::max();
    for (const auto& line : lines()) {
        for (const auto& point : line.points) {
            if (point.index < firstIndex || point.index > lastIndex) continue;
            outMin = std::min(outMin, point.value);
            outMax = std::max(outMax, point.value);
        }
    }
    for (const auto& bar : bars()) {
        if (bar.index < firstIndex || bar.index > lastIndex) continue;
        outMin = std::min(outMin, bar.value);
        outMax = std::max(outMax, bar.value);
    }
    if (!std::isfinite(outMin) || !std::isfinite(outMax)) {
        outMin = -1.0;
        outMax = 1.0;
        return;
    }
    const double extent = std::max(std::abs(outMin), std::abs(outMax)) * 1.1;
    outMin = -std::max(extent, 1e-9);
    outMax =  std::max(extent, 1e-9);
}

} // namespace vc
