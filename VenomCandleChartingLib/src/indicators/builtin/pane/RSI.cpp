#include "indicators/builtin/pane/RSI.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "data/CandleSeries.h"

namespace vc {

RSI::RSI(int period, Color lineColor, Color obColor, Color osColor)
    : m_period(std::max(period, 2))
    , m_lineColor(lineColor)
    , m_obColor(obColor)
    , m_osColor(osColor)
{
    addIntParam("Length", &m_period, 2, 500);
    addDoubleParam("Overbought level", &m_obLevel, 50.0, 100.0, "%.0f");
    addDoubleParam("Oversold level",   &m_osLevel,   0.0,  50.0, "%.0f");
    addColorParam("RSI line", &m_lineColor);
    addColorParam("Overbought line", &m_obColor);
    addColorParam("Oversold line",   &m_osColor);
}

void RSI::computeValueRange(double& outMin, double& outMax) const
{
    outMin = 0.0;
    outMax = 100.0;
}

void RSI::computeAll(const CandleSeries& series)
{
    m_pendingLines.clear();
    const std::size_t sz = series.size();
    if (sz < static_cast<std::size_t>(m_period) + 1) {
        return;
    }

    IndicatorLine rsiLine;
    rsiLine.color     = m_lineColor;
    rsiLine.lineWidth = 1.5f;
    rsiLine.label     = std::string("RSI(") + std::to_string(m_period) + ")";
    rsiLine.points.reserve(sz - static_cast<std::size_t>(m_period));

    // ---- Seed: simple average of first `period` changes ----
    double avgGain = 0.0;
    double avgLoss = 0.0;
    for (int i = 1; i <= m_period; ++i) {
        const double chg = series[static_cast<std::size_t>(i)].close
                         - series[static_cast<std::size_t>(i - 1)].close;
        if (chg > 0.0) avgGain += chg;
        else           avgLoss -= chg;
    }
    avgGain /= static_cast<double>(m_period);
    avgLoss /= static_cast<double>(m_period);

    const std::size_t firstIdx = static_cast<std::size_t>(m_period);
    if (avgLoss < 1e-15) {
        rsiLine.points.push_back({firstIdx, 100.0});
    } else {
        rsiLine.points.push_back({firstIdx, 100.0 - 100.0 / (1.0 + avgGain / avgLoss)});
    }

    // ---- Wilder smoothing ----
    for (std::size_t i = firstIdx + 1; i < sz; ++i) {
        const double chg  = series[i].close - series[i - 1].close;
        const double gain = chg > 0.0 ?  chg : 0.0;
        const double loss = chg < 0.0 ? -chg : 0.0;
        avgGain = (avgGain * static_cast<double>(m_period - 1) + gain)
                / static_cast<double>(m_period);
        avgLoss = (avgLoss * static_cast<double>(m_period - 1) + loss)
                / static_cast<double>(m_period);
        double rsi = 100.0;
        if (avgLoss >= 1e-15) {
            rsi = 100.0 - 100.0 / (1.0 + avgGain / avgLoss);
        }
        rsiLine.points.push_back({i, rsi});
    }

    // Overbought / oversold reference lines.
    char buf[32];

    IndicatorLine ob;
    ob.color     = m_obColor;
    ob.lineWidth = 0.8f;
    std::snprintf(buf, sizeof(buf), "OB(%.0f)", m_obLevel);
    ob.label     = buf;
    ob.points    = {{firstIdx, m_obLevel}, {sz - 1, m_obLevel}};

    IndicatorLine os;
    os.color     = m_osColor;
    os.lineWidth = 0.8f;
    std::snprintf(buf, sizeof(buf), "OS(%.0f)", m_osLevel);
    os.label     = buf;
    os.points    = {{firstIdx, m_osLevel}, {sz - 1, m_osLevel}};

    m_pendingLines.push_back(std::move(rsiLine));
    m_pendingLines.push_back(std::move(ob));
    m_pendingLines.push_back(std::move(os));
}

bool RSI::computeIncremental(const CandleSeries& series, std::size_t /*from*/)
{
    computeAll(series);
    return true;
}

} // namespace vc
