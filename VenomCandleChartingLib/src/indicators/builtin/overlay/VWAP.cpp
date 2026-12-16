#include "indicators/builtin/overlay/VWAP.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <deque>
#include <string>

#include "data/CandleSeries.h"

namespace vc {

VWAP::VWAP(Color color) : m_color(color)
{
    addColorParam("Line color", &m_color, true);
    addIntParam("Period (bars, 0 = session)", &m_period, 0, 2000);
    addIntParam("Standard deviation bands", &m_deviationBands, 0, 4);
}

void VWAP::onSettingsChanged()
{
    m_period = std::clamp(m_period, 0, 2000);
    m_deviationBands = std::clamp(m_deviationBands, 0, 4);
}

std::string VWAP::legendLabel(const CandleSeries& /*series*/) const
{
    char buf[48];
    if (!lines().empty() && !lines()[0].points.empty()) {
        std::snprintf(buf, sizeof(buf), "VWAP: %.2f", lines()[0].points.back().value);
    } else {
        return "VWAP";
    }
    return buf;
}

void VWAP::computeAll(const CandleSeries& series)
{
    m_pendingLines.clear();
    if (series.empty()) { m_cumulativePV = 0.0; m_cumulativeVol = 0.0; return; }

    std::vector<IndicatorLine> lines(static_cast<std::size_t>(1 + 2 * m_deviationBands));
    lines[0].color = m_color;
    lines[0].lineWidth = 1.5f;
    lines[0].label = "VWAP";
    lines[0].points.reserve(series.size());
    for (int band = 1; band <= m_deviationBands; ++band) {
        for (int side = 0; side < 2; ++side) {
            auto& line = lines[static_cast<std::size_t>(1 + (band - 1) * 2 + side)];
            line.color = m_color;
            line.color.a *= band == 1 ? 0.75f : 0.5f;
            line.lineWidth = band == 1 ? 1.0f : 0.8f;
            line.label = std::string("VWAP ") + (side == 0 ? "+" : "-") + std::to_string(band) + " SD";
            line.points.reserve(series.size());
        }
    }

    // Intraday VWAP restarts at each exchange calendar day. Timestamps are
    // stored in UTC; for NSE, the UTC and local trading dates are identical.
    // A nonzero period limits the calculation to the latest N bars in session.
    constexpr TimestampNs nsPerDay = 86'400'000'000'000LL;
    struct Sample { double price; double volume; };
    std::deque<Sample> window;
    double pv = 0.0, vol = 0.0;
    double priceSquaredVolume = 0.0;
    TimestampNs currentDay = 0;
    bool haveDay = false;
    for (std::size_t i = 0; i < series.size(); ++i) {
        const auto& c = series[i];
        TimestampNs day = c.openTime / nsPerDay;
        if (c.openTime < 0 && c.openTime % nsPerDay != 0) --day;
        if (!haveDay || day != currentDay) {
            currentDay = day;
            haveDay = true;
            pv = 0.0;
            vol = 0.0;
            priceSquaredVolume = 0.0;
            window.clear();
        }
        const double tp = (c.high + c.low + c.close) / 3.0;
        const double volume = std::max(c.volume, 0.0);
        window.push_back({tp, volume});
        pv += tp * volume;
        vol += volume;
        priceSquaredVolume += tp * tp * volume;
        if (m_period > 0) {
            while (window.size() > static_cast<std::size_t>(m_period)) {
                const Sample old = window.front();
                window.pop_front();
                pv -= old.price * old.volume;
                vol -= old.volume;
                priceSquaredVolume -= old.price * old.price * old.volume;
            }
        }
        if (vol > 0.0) {
            const double mean = pv / vol;
            const double deviation = std::sqrt(std::max(0.0, priceSquaredVolume / vol - mean * mean));
            lines[0].points.push_back({i, mean});
            for (int band = 1; band <= m_deviationBands; ++band) {
                const double offset = static_cast<double>(band) * deviation;
                lines[static_cast<std::size_t>(1 + (band - 1) * 2)].points.push_back({i, mean + offset});
                lines[static_cast<std::size_t>(2 + (band - 1) * 2)].points.push_back({i, mean - offset});
            }
        }
    }
    m_cumulativePV = pv; m_cumulativeVol = vol;
    m_pendingLines = std::move(lines);
}

bool VWAP::computeIncremental(const CandleSeries& series, std::size_t /*from*/)
{
    computeAll(series); return true;
}

} // namespace vc
