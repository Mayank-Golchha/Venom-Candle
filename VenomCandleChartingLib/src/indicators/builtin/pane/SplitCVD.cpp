#include "indicators/builtin/pane/SplitCVD.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include <imgui.h>

#include "data/CandleSeries.h"

namespace vc {
namespace {
constexpr TimestampNs kUtcDayNs = 86'400LL * 1'000'000'000LL;

std::int64_t utcDay(TimestampNs timestamp) noexcept
{
    std::int64_t day = timestamp / kUtcDayNs;
    if (timestamp < 0 && timestamp % kUtcDayNs) --day;
    return day;
}

std::size_t barForTimestamp(const CandleSeries& series, TimestampNs timestamp)
{
    const auto& bars = series.candles();
    const auto it = std::upper_bound(bars.begin(), bars.end(), timestamp,
        [](TimestampNs time, const Candle& candle) { return time < candle.openTime; });
    return it == bars.begin() ? 0 : static_cast<std::size_t>((it - bars.begin()) - 1);
}
} // namespace

SplitCVD::SplitCVD()
{
    addColorParam("Buy line", &m_buyColor);
    addColorParam("Sell line", &m_sellColor);
    addBoolParam("Reset each UTC session", &m_resetEachSession);
}

bool SplitCVD::drawSettingsUi()
{
    const bool changed = Indicator::drawSettingsUi();
    if (ImGui::Button("Reset CVD")) {
        m_resetRequested.store(true, std::memory_order_release);
        invalidate();
    }
    ImGui::SameLine();
    ImGui::TextDisabled("from the next incoming tick");
    return changed;
}

void SplitCVD::onTicks(const CandleSeries& series, std::span<const Tick> ticks)
{
    if (!m_seeded || series.empty()) return; // first update seeds history from footprints

    if (m_resetRequested.exchange(false, std::memory_order_acq_rel)) {
        m_state.reset();
        const std::size_t index = series.size() - 1;
        const TimestampNs barTime = series[index].openTime;
        m_activeSession = utcDay(barTime);
        m_state.points.push_back({barTime, 0.0, 0.0, index});
    }

    for (const Tick& tick : ticks) {
        if (!std::isfinite(tick.quantity) || tick.quantity <= 0.0 || tick.side == TradeSide::Unknown)
            continue;
        const std::size_t index = barForTimestamp(series, tick.timestamp);
        if (!m_state.points.empty() && index < m_state.points.back().barIndex) {
            // A late trade changes a prior bar; rebuild from the revised
            // footprint snapshot on the next update instead of corrupting the
            // cumulative order with an out-of-sequence append.
            m_needsSeed = true;
            invalidate();
            return;
        }
        const std::int64_t session = utcDay(tick.timestamp);
        if (m_resetEachSession && session != m_activeSession) {
            m_state.cum_buy_vol = 0.0;
            m_state.cum_sell_vol = 0.0;
            m_activeSession = session;
        }
        if (tick.side == TradeSide::Buy) m_state.cum_buy_vol += tick.quantity;
        else if (tick.side == TradeSide::Sell) m_state.cum_sell_vol += tick.quantity;

        if (!m_state.points.empty() && m_state.points.back().barIndex == index) {
            auto& point = m_state.points.back();
            point.timestamp = tick.timestamp;
            point.cum_buy_vol = m_state.cum_buy_vol;
            point.cum_sell_vol = m_state.cum_sell_vol;
        } else {
            m_state.points.push_back({tick.timestamp, m_state.cum_buy_vol, m_state.cum_sell_vol, index});
        }
    }
}

bool SplitCVD::computeTickUpdate(const CandleSeries& series)
{
    // The retained CVD state is one point per candle, not a copy of the tick
    // stream. Rebuild only the two render lines from this compact state.
    computeAll(series, FootprintView{});
    return true;
}

void SplitCVD::computeAll(const CandleSeries& series, const FootprintView& footprints)
{
    m_pendingLines.clear();
    if (series.empty()) return;

    const bool seriesReplaced = m_seeded &&
        (series.size() < m_lastSeriesSize || series[0].openTime != m_firstBarTime);
    if (!m_seeded || m_needsSeed || seriesReplaced) {
        m_state.reset();
        m_activeSession = std::numeric_limits<std::int64_t>::min();
        for (std::size_t i = 0; i < series.size(); ++i) {
            const TimestampNs timestamp = series[i].openTime;
            const std::int64_t session = utcDay(timestamp);
            if (m_resetEachSession && session != m_activeSession) {
                m_state.cum_buy_vol = 0.0;
                m_state.cum_sell_vol = 0.0;
                m_activeSession = session;
            }
            double buyVolume = 0.0;
            double sellVolume = 0.0;
            if (const FootprintLevels* levels = footprints.forCandle(timestamp)) {
                for (const FootprintLevel& level : *levels) {
                    buyVolume += std::max(0.0, level.buy);
                    sellVolume += std::max(0.0, level.sell);
                }
            }
            m_state.cum_buy_vol += buyVolume;
            m_state.cum_sell_vol += sellVolume;
            m_state.points.push_back({timestamp, m_state.cum_buy_vol, m_state.cum_sell_vol, i});
        }
        m_firstBarTime = series[0].openTime;
        m_lastSeriesSize = series.size();
        m_seeded = true;
        m_needsSeed = false;
    } else if (m_resetRequested.exchange(false, std::memory_order_acq_rel)) {
        m_state.reset();
        const std::size_t index = series.size() - 1;
        m_activeSession = utcDay(series.back().openTime);
        m_state.points.push_back({series.back().openTime, 0.0, 0.0, index});
    }
    m_lastSeriesSize = series.size();

    IndicatorLine buy;
    buy.color = m_buyColor;
    buy.lineWidth = 1.8f;
    buy.label = "Aggressive Buy Cumulative Volume";
    buy.stepped = true;
    IndicatorLine sell;
    sell.color = m_sellColor;
    sell.lineWidth = 1.8f;
    sell.label = "Aggressive Sell Cumulative Volume";
    sell.stepped = true;
    buy.points.reserve(m_state.points.size());
    sell.points.reserve(m_state.points.size());
    for (const auto& point : m_state.points) {
        if (point.barIndex >= series.size()) continue;
        buy.points.push_back({point.barIndex, point.cum_buy_vol});
        sell.points.push_back({point.barIndex, point.cum_sell_vol});
    }
    if (!buy.points.empty()) m_pendingLines.push_back(std::move(buy));
    if (!sell.points.empty()) m_pendingLines.push_back(std::move(sell));
}

void SplitCVD::computeValueRange(double& outMin, double& outMax) const
{
    outMin = 0.0;
    outMax = 1.0;
    for (const auto& line : lines()) for (const auto& point : line.points) {
        outMin = std::min(outMin, point.value);
        outMax = std::max(outMax, point.value);
    }
    if (outMax <= outMin) outMax = outMin + 1.0;
    const double pad = (outMax - outMin) * 0.05;
    outMin -= pad;
    outMax += pad;
}

void SplitCVD::computeVisibleValueRange(std::size_t firstIndex, std::size_t lastIndex,
                                        double& outMin, double& outMax) const
{
    outMin = std::numeric_limits<double>::max();
    outMax = std::numeric_limits<double>::lowest();
    for (const auto& line : lines()) for (const auto& point : line.points) {
        if (point.index < firstIndex || point.index > lastIndex) continue;
        outMin = std::min(outMin, point.value);
        outMax = std::max(outMax, point.value);
    }
    if (!std::isfinite(outMin) || !std::isfinite(outMax)) {
        outMin = 0.0; outMax = 1.0; return;
    }
    if (outMax <= outMin) outMax = outMin + 1.0;
    const double pad = (outMax - outMin) * 0.05;
    outMin -= pad;
    outMax += pad;
}

} // namespace vc
