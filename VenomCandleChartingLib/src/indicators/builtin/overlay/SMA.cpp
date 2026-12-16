#include "indicators/builtin/overlay/SMA.h"

#include <algorithm>
#include <cstdio>

#include "data/CandleSeries.h"

namespace vc {

SMA::SMA(int period, Color color)
    : m_period(std::max(period, 1))
    , m_color(color)
{
    addIntParam("Length", &m_period, 1, 500);
    addColorParam("Line color", &m_color);
}

std::string SMA::legendLabel(const CandleSeries& /*series*/) const
{
    char buf[64];
    if (!lines().empty() && !lines()[0].points.empty()) {
        std::snprintf(buf, sizeof(buf), "SMA(%d): %.2f",
                      m_period, lines()[0].points.back().value);
    } else {
        std::snprintf(buf, sizeof(buf), "SMA(%d)", m_period);
    }
    return buf;
}

void SMA::computeAll(const CandleSeries& series)
{
    m_pendingLines.clear();
    const std::size_t sz = series.size();
    const std::size_t p  = static_cast<std::size_t>(m_period);
    if (sz < p) return;

    IndicatorLine line;
    line.color     = m_color;
    line.lineWidth = 1.5f;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "SMA(%d)", m_period);
    line.label = buf;
    line.points.reserve(sz - p + 1);

    double sum = 0.0;
    for (std::size_t i = 0; i < p - 1; ++i) sum += series[i].close;
    for (std::size_t i = p - 1; i < sz; ++i) {
        sum += series[i].close;
        line.points.push_back({i, sum / static_cast<double>(m_period)});
        sum -= series[i - p + 1].close;
    }
    m_pendingLines.push_back(std::move(line));
}

bool SMA::computeIncremental(const CandleSeries& series, std::size_t /*from*/)
{
    computeAll(series);
    return true;
}

} // namespace vc
