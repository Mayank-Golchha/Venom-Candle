#include "indicators/builtin/overlay/BollingerBands.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "data/CandleSeries.h"

namespace vc {

BollingerBands::BollingerBands(int period, double multiplier,
                                Color midColor, Color bandColor, Color fillColor)
    : m_period(std::max(period, 2))
    , m_mult(multiplier)
    , m_midColor(midColor)
    , m_bandColor(bandColor)
    , m_fillColor(fillColor)
{
    addIntParam("Length", &m_period, 2, 500);
    addDoubleParam("Multiplier", &m_mult, 0.1, 5.0, "%.1f");
    addColorParam("Middle line", &m_midColor);
    addColorParam("Band lines", &m_bandColor);
    addColorParam("Fill", &m_fillColor);
}

std::string BollingerBands::legendLabel(const CandleSeries& /*series*/) const
{
    char buf[80];
    if (!lines().empty() && !lines()[0].points.empty()) {
        std::snprintf(buf, sizeof(buf), "BB(%d, %.1f): %.2f",
                      m_period, m_mult, lines()[0].points.back().value);
    } else {
        std::snprintf(buf, sizeof(buf), "BB(%d, %.1f)", m_period, m_mult);
    }
    return buf;
}

void BollingerBands::computeAll(const CandleSeries& series)
{
    m_pendingLines.clear();
    m_pendingBands.clear();

    const std::size_t sz = series.size();
    const std::size_t p  = static_cast<std::size_t>(m_period);
    if (sz < p) return;

    IndicatorLine mid;
    mid.color = m_midColor; mid.lineWidth = 1.2f;
    char buf[32]; std::snprintf(buf, sizeof(buf), "BB mid(%d)", m_period);
    mid.label = buf;

    IndicatorBand band;
    band.fillColor  = m_fillColor;
    band.upperColor = m_bandColor;
    band.lowerColor = m_bandColor;
    band.lineWidth  = 1.0f;

    const std::size_t count = sz - p + 1;
    mid.points.reserve(count);
    band.upper.reserve(count);
    band.lower.reserve(count);

    for (std::size_t i = p - 1; i < sz; ++i) {
        double sum = 0.0, sq = 0.0;
        for (std::size_t j = i - p + 1; j <= i; ++j) {
            const double c = series[j].close;
            sum += c; sq += c * c;
        }
        const double mean  = sum / static_cast<double>(p);
        const double var   = sq  / static_cast<double>(p) - mean * mean;
        const double sigma = std::sqrt(std::max(var, 0.0));
        mid.points.push_back({i, mean});
        band.upper.push_back({i, mean + m_mult * sigma});
        band.lower.push_back({i, mean - m_mult * sigma});
    }

    m_pendingLines.push_back(std::move(mid));
    m_pendingBands.push_back(std::move(band));
}

bool BollingerBands::computeIncremental(const CandleSeries& series, std::size_t /*from*/)
{
    computeAll(series);
    return true;
}

} // namespace vc
