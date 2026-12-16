#include "indicators/builtin/overlay/EMA.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "data/CandleSeries.h"

namespace vc {

EMA::EMA(int period, Color color)
    : m_period(std::max(period, 1))
    , m_color(color)
    , m_k(2.0 / (static_cast<double>(m_period) + 1.0))
{
    addIntParam("Length", &m_period, 1, 500);
    addColorParam("Line color", &m_color);
}

std::string EMA::legendLabel(const CandleSeries& /*series*/) const
{
    char buf[64];
    if (!lines().empty() && !lines()[0].points.empty()) {
        std::snprintf(buf, sizeof(buf), "EMA(%d): %.2f",
                      m_period, lines()[0].points.back().value);
    } else {
        std::snprintf(buf, sizeof(buf), "EMA(%d)", m_period);
    }
    return buf;
}

void EMA::onSettingsChanged()
{
    m_k = 2.0 / (static_cast<double>(m_period) + 1.0);
}

void EMA::computeAll(const CandleSeries& series)
{
    m_pendingLines.clear();
    const std::size_t sz = series.size();
    if (sz < static_cast<std::size_t>(m_period)) {
        m_lastEma = 0.0; m_lastIndex = 0;
        return;
    }

    IndicatorLine line;
    line.color     = m_color;
    line.lineWidth = 1.5f;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "EMA(%d)", m_period);
    line.label = buf;
    line.points.reserve(sz - static_cast<std::size_t>(m_period) + 1);

    double ema = 0.0;
    for (int i = 0; i < m_period; ++i) {
        ema += series[static_cast<std::size_t>(i)].close;
    }
    ema /= static_cast<double>(m_period);
    line.points.push_back({static_cast<std::size_t>(m_period - 1), ema});

    for (std::size_t i = static_cast<std::size_t>(m_period); i < sz; ++i) {
        ema = series[i].close * m_k + ema * (1.0 - m_k);
        line.points.push_back({i, ema});
    }

    m_lastEma   = ema;
    m_lastIndex = sz - 1;
    m_pendingLines.push_back(std::move(line));
}

bool EMA::computeIncremental(const CandleSeries& series, std::size_t /*from*/)
{
    computeAll(series);
    return true;
}

} // namespace vc
