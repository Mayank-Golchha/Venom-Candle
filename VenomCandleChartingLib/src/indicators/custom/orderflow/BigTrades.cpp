#include "indicators/custom/orderflow/BigTrades.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <deque>
#include <fstream>
#include <iomanip>
#include <limits>
#include <set>
#include <string>

#include "data/CandleSeries.h"

namespace vc {
namespace {

class RollingQuantile {
public:
    explicit RollingQuantile(double percentile) : m_percentile(std::clamp(percentile, 0.50, 0.999)) {}

    void add(double value)
    {
        if (!(value > 0.0) || !std::isfinite(value)) return;
        if (m_lower.empty() || value <= *m_lower.rbegin()) m_lower.insert(value);
        else m_upper.insert(value);
        m_order.push_back(value);
        rebalance();
    }

    void limit(std::size_t maxSamples)
    {
        while (m_order.size() > maxSamples) {
            const double old = m_order.front();
            m_order.pop_front();
            auto it = m_lower.find(old);
            if (it != m_lower.end()) m_lower.erase(it);
            else if ((it = m_upper.find(old)) != m_upper.end()) m_upper.erase(it);
            rebalance();
        }
    }

    [[nodiscard]] bool empty() const noexcept { return m_order.empty(); }
    [[nodiscard]] std::size_t size() const noexcept { return m_order.size(); }
    [[nodiscard]] double value() const noexcept
    { return m_lower.empty() ? 0.0 : *m_lower.rbegin(); }

private:
    void rebalance()
    {
        const std::size_t n = m_order.size();
        const std::size_t target = n == 0 ? 0 : std::clamp<std::size_t>(
            static_cast<std::size_t>(std::ceil(m_percentile * static_cast<double>(n))), 1, n);
        while (m_lower.size() > target) {
            auto it = std::prev(m_lower.end());
            m_upper.insert(*it);
            m_lower.erase(it);
        }
        while (m_lower.size() < target && !m_upper.empty()) {
            auto it = m_upper.begin();
            m_lower.insert(*it);
            m_upper.erase(it);
        }
        while (!m_lower.empty() && !m_upper.empty()
               && *m_lower.rbegin() > *m_upper.begin()) {
            const double low = *m_lower.rbegin();
            const double high = *m_upper.begin();
            m_lower.erase(std::prev(m_lower.end()));
            m_upper.erase(m_upper.begin());
            m_lower.insert(high);
            m_upper.insert(low);
        }
    }

    double m_percentile;
    std::multiset<double> m_lower;
    std::multiset<double> m_upper;
    std::deque<double> m_order;
};

std::string compactSize(double value)
{
    const double magnitude = std::abs(value);
    if (magnitude >= 1'000'000.0) {
        char text[24];
        std::snprintf(text, sizeof(text), "%.1fM", value / 1'000'000.0);
        return text;
    }
    if (magnitude >= 1'000.0) {
        char text[24];
        std::snprintf(text, sizeof(text), "%.1fk", value / 1'000.0);
        return text;
    }
    char text[24];
    std::snprintf(text, sizeof(text), "%.0f", value);
    return text;
}

std::string safeSymbol(std::string_view symbol)
{
    std::string safe(symbol);
    std::uint64_t hash = 1469598103934665603ULL;
    for (char& ch : safe) {
        hash ^= static_cast<unsigned char>(ch);
        hash *= 1099511628211ULL;
        if (!(std::isalnum(static_cast<unsigned char>(ch)) || ch == '-' || ch == '_')) ch = '_';
    }
    char suffix[20];
    std::snprintf(suffix, sizeof(suffix), "_%016llx",
                  static_cast<unsigned long long>(hash));
    return (safe.empty() ? "default" : safe) + suffix;
}

} // namespace

BigTrades::BigTrades(std::filesystem::path stateDirectory)
    : m_stateDirectory(std::move(stateDirectory))
{
    if (m_stateDirectory.empty())
        m_stateDirectory = std::filesystem::path("config") / "indicators" / "orderflow" / "BigTrades";
    addBoolParam("Visible", &visible);
    addBoolParam("Automatic percentile threshold", &m_automaticThreshold);
    addDoubleParam("Manual threshold", &m_manualThreshold, 0.0, 1e12, "%.2f");
    addFloatParam("Automatic percentile", &m_percentile, 50.0f, 99.9f, "%.1f%%");
    addIntParam("Rolling sample count", &m_sampleCount, 20, 100000);
    addIntChoiceParam("Minimum intensity", &m_minIntensity, {"Low", "Medium", "Strong"});
    addDoubleParam("Minimum size", &m_minimumSize, 0.0, 1e12, "%.2f");
    addDoubleParam("Maximum size (0 = unlimited)", &m_maximumSize, 0.0, 1e12, "%.2f");
    addBoolParam("Use notional instead of quantity", &m_useNotional);
    addBoolParam("Adjust threshold for volatility", &m_volatilityAdjust);
    addBoolParam("Recalibrate each candle", &m_recalibrateEachCandle);
    addIntParam("Recalibration interval (candles)", &m_recalibrationCandles, 1, 1000);
    addBoolParam("Show aggressive buys", &m_showBuys);
    addBoolParam("Show aggressive sells", &m_showSells);
    addBoolParam("Diamond bubbles", &m_diamond);
    addBoolParam("Show size labels", &m_showLabels);
    addFloatParam("Minimum bubble radius (% candle width)", &m_minRadius, 2.0f, 20.0f, "%.1f%%");
    addFloatParam("Maximum bubble radius (% candle width)", &m_maxRadius, 5.0f, 40.0f, "%.1f%%");
    addFloatParam("Medium intensity ratio", &m_mediumRatio, 1.1f, 5.0f, "%.2fx");
    addFloatParam("Strong intensity ratio", &m_strongRatio, 1.5f, 10.0f, "%.2fx");
    addColorParam("Buy bubble color", &m_buyColor);
    addColorParam("Sell bubble color", &m_sellColor);
}

BigTrades::~BigTrades()
{
    saveState();
}

void BigTrades::setActiveSymbol(std::string_view symbol)
{
    if (symbol == m_activeSymbol) return;
    if (!m_activeSymbol.empty()) saveState();
    m_activeSymbol.assign(symbol);
    loadState();
    resetSettingsDraft();
    invalidate();
}

void BigTrades::invalidate() noexcept
{
    OverlayIndicator::invalidate();
    m_forceRebuild = true;
}

void BigTrades::onSettingsChanged()
{
    if (m_maxRadius < m_minRadius) std::swap(m_maxRadius, m_minRadius);
    m_strongRatio = std::max(m_strongRatio, m_mediumRatio);
    saveState();
}

std::filesystem::path BigTrades::statePath() const
{
    return m_stateDirectory / (safeSymbol(m_activeSymbol) + ".ini");
}

void BigTrades::loadState()
{
    if (m_activeSymbol.empty()) return;
    std::ifstream in(statePath());
    if (!in) return;
    std::string key;
    while (in >> key) {
        if (key == "visible") in >> visible;
        else if (key == "auto") in >> m_automaticThreshold;
        else if (key == "manual") in >> m_manualThreshold;
        else if (key == "percentile") in >> m_percentile;
        else if (key == "sample") in >> m_sampleCount;
        else if (key == "minIntensity") in >> m_minIntensity;
        else if (key == "minimum") in >> m_minimumSize;
        else if (key == "maximum") in >> m_maximumSize;
        else if (key == "notional") in >> m_useNotional;
        else if (key == "volatility") in >> m_volatilityAdjust;
        else if (key == "recalibrate") in >> m_recalibrateEachCandle;
        else if (key == "recalibrationCandles") in >> m_recalibrationCandles;
        else if (key == "buys") in >> m_showBuys;
        else if (key == "sells") in >> m_showSells;
        else if (key == "diamond") in >> m_diamond;
        else if (key == "labels") in >> m_showLabels;
        else if (key == "minRadius") in >> m_minRadius;
        else if (key == "maxRadius") in >> m_maxRadius;
        else if (key == "mediumRatio") in >> m_mediumRatio;
        else if (key == "strongRatio") in >> m_strongRatio;
        else if (key == "buyColor") in >> m_buyColor.r >> m_buyColor.g >> m_buyColor.b >> m_buyColor.a;
        else if (key == "sellColor") in >> m_sellColor.r >> m_sellColor.g >> m_sellColor.b >> m_sellColor.a;
        else { std::string ignored; std::getline(in, ignored); }
    }
    m_sampleCount = std::clamp(m_sampleCount, 20, 100000);
    m_minIntensity = std::clamp(m_minIntensity, 0, 2);
    m_percentile = std::clamp(m_percentile, 50.0f, 99.9f);
    if (m_maxRadius < m_minRadius) std::swap(m_maxRadius, m_minRadius);
    m_strongRatio = std::max(m_strongRatio, m_mediumRatio);
}

void BigTrades::saveState() const
{
    if (m_activeSymbol.empty() || m_stateDirectory.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(m_stateDirectory, ec);
    std::ofstream out(statePath(), std::ios::trunc);
    if (!out) return;
    out << std::setprecision(9)
        << "visible " << visible << '\n'
        << "auto " << m_automaticThreshold << '\n'
        << "manual " << m_manualThreshold << '\n'
        << "percentile " << m_percentile << '\n'
        << "sample " << m_sampleCount << '\n'
        << "minIntensity " << m_minIntensity << '\n'
        << "minimum " << m_minimumSize << '\n'
        << "maximum " << m_maximumSize << '\n'
        << "notional " << m_useNotional << '\n'
        << "volatility " << m_volatilityAdjust << '\n'
        << "recalibrate " << m_recalibrateEachCandle << '\n'
        << "recalibrationCandles " << m_recalibrationCandles << '\n'
        << "buys " << m_showBuys << '\n'
        << "sells " << m_showSells << '\n'
        << "diamond " << m_diamond << '\n'
        << "labels " << m_showLabels << '\n'
        << "minRadius " << m_minRadius << '\n'
        << "maxRadius " << m_maxRadius << '\n'
        << "mediumRatio " << m_mediumRatio << '\n'
        << "strongRatio " << m_strongRatio << '\n'
        << "buyColor " << m_buyColor.r << ' ' << m_buyColor.g << ' ' << m_buyColor.b << ' ' << m_buyColor.a << '\n'
        << "sellColor " << m_sellColor.r << ' ' << m_sellColor.g << ' ' << m_sellColor.b << ' ' << m_sellColor.a << '\n';
}

void BigTrades::updateVisibleRange(const CandleSeries& series, const FootprintView& footprints,
                                   std::size_t first, std::size_t last)
{
    if (series.empty() || first >= series.size()) {
        m_pendingEvents.clear();
        m_hasPending = true;
        m_cachedSeriesRevision = series.revision();
        m_cachedFootprintRevision = footprints.revision();
        m_cachedSeriesSize = 0;
        m_forceRebuild = false;
        return;
    }
    last = std::min(last, series.size() - 1);
    if (last < first) last = first;
    const bool sameRange = first == m_cachedFirst && last == m_cachedLast
        && series.size() == m_cachedSeriesSize
        && series[first].openTime == m_cachedFirstTime
        && series[last].openTime == m_cachedLastTime;
    if (!m_forceRebuild && sameRange
        && series.revision() == m_cachedSeriesRevision
        && footprints.revision() == m_cachedFootprintRevision) return;

    const std::size_t sampleLimit = static_cast<std::size_t>(std::clamp(m_sampleCount, 20, 100000));
    RollingQuantile rolling(static_cast<double>(m_percentile) / 100.0);
    std::deque<double> ranges;
    double rangeSum = 0.0;
    double currentThreshold = std::max(m_manualThreshold, 1e-9);
    m_pendingEvents.clear();
    m_pendingEvents.reserve(std::min<std::size_t>((last - first + 1) * 20, 100000));
    std::vector<double> candleSamples;
    for (std::size_t i = first; i <= last; ++i) {
        const Candle& candle = series[i];
        const double candleRange = std::max(0.0, candle.high - candle.low);
        if (m_automaticThreshold && (m_recalibrateEachCandle
            || (i - first) % static_cast<std::size_t>(std::max(1, m_recalibrationCandles)) == 0)) {
            if (rolling.size() >= std::min<std::size_t>(20, sampleLimit)) currentThreshold = rolling.value();
        }
        double threshold = m_automaticThreshold ? currentThreshold : std::max(m_manualThreshold, 1e-9);
        if (m_volatilityAdjust && !ranges.empty() && rangeSum > 0.0) {
            const double averageRange = rangeSum / static_cast<double>(ranges.size());
            threshold *= std::clamp(candleRange / averageRange, 0.5, 2.0);
        }
        threshold = std::max(threshold, 1e-9);

        const FootprintLevels* levels = footprints.forCandle(candle.openTime);
        candleSamples.clear();
        if (levels != nullptr) {
            for (const FootprintLevel& level : *levels) {
                // Detect unusual aggressive volume in the aggregated row, but
                // anchor the marker to the largest constituent execution.
                const double buyQuantity = level.buy;
                const double sellQuantity = level.sell;
                const double buyPrice = level.largestBuyTradePrice > 0.0
                    ? level.largestBuyTradePrice : (level.lowPrice() + level.highPrice()) * 0.5;
                const double sellPrice = level.largestSellTradePrice > 0.0
                    ? level.largestSellTradePrice : (level.lowPrice() + level.highPrice()) * 0.5;
                const double buySize = m_useNotional ? buyQuantity * buyPrice : buyQuantity;
                const double sellSize = m_useNotional ? sellQuantity * sellPrice : sellQuantity;
                if (buyQuantity > 0.0 && std::isfinite(buySize)) candleSamples.push_back(buySize);
                if (sellQuantity > 0.0 && std::isfinite(sellSize)) candleSamples.push_back(sellSize);

                const auto addEvent = [&](double quantity, double size, double price,
                                          TimestampNs timestamp, BigTradeSide side) {
                    if (!(quantity > 0.0) || !std::isfinite(price) || !std::isfinite(size)) return;
                    if (size < m_minimumSize || (m_maximumSize > 0.0 && size > m_maximumSize)) return;
                    if (side == BigTradeSide::Buy && !m_showBuys) return;
                    if (side == BigTradeSide::Sell && !m_showSells) return;
                    const double ratio = size / threshold;
                    BigTradeIntensity intensity = BigTradeIntensity::Low;
                    if (ratio >= m_strongRatio) intensity = BigTradeIntensity::Strong;
                    else if (ratio >= m_mediumRatio) intensity = BigTradeIntensity::Medium;
                    if (static_cast<int>(intensity) < m_minIntensity || ratio < 1.0) return;
                    const double strength = std::clamp((ratio - 1.0) / std::max(1.0, m_strongRatio - 1.0), 0.0, 1.0);
                    const float radius = m_minRadius + (m_maxRadius - m_minRadius) * static_cast<float>(strength);
                    m_pendingEvents.push_back({i, timestamp, price, size, strength, radius, side, intensity,
                                               m_showLabels ? compactSize(size) : std::string{}});
                };
                const TimestampNs fallbackTime = candle.openTime + series.timeframe().nanoseconds() / 2;
                addEvent(buyQuantity, buySize, buyPrice,
                    level.largestBuyTradeTime != 0 ? level.largestBuyTradeTime : fallbackTime,
                    BigTradeSide::Buy);
                addEvent(sellQuantity, sellSize, sellPrice,
                    level.largestSellTradeTime != 0 ? level.largestSellTradeTime : fallbackTime,
                    BigTradeSide::Sell);
            }
        }
        // Update the rolling distribution after this candle so all levels in
        // it share a threshold and do not depend on price-row iteration order.
        for (double sample : candleSamples) rolling.add(sample);
        rolling.limit(sampleLimit);
        ranges.push_back(candleRange);
        rangeSum += candleRange;
        if (ranges.size() > 20) {
            rangeSum -= ranges.front();
            ranges.pop_front();
        }
    }

    m_hasPending = true;
    m_cachedFirst = first;
    m_cachedLast = last;
    m_cachedFirstTime = series[first].openTime;
    m_cachedLastTime = series[last].openTime;
    m_cachedSeriesSize = series.size();
    m_cachedSeriesRevision = series.revision();
    m_cachedFootprintRevision = footprints.revision();
    m_cachedSampleCount = m_sampleCount;
    m_cachedPercentile = m_percentile;
    m_cachedManualThreshold = m_manualThreshold;
    m_cachedAuto = m_automaticThreshold;
    m_cachedNotional = m_useNotional;
    m_cachedVolatilityAdjust = m_volatilityAdjust;
    m_forceRebuild = false;
}

void BigTrades::commitVisibleRange()
{
    if (!m_hasPending) return;
    m_events = std::move(m_pendingEvents);
    m_pendingEvents.clear();
    m_hasPending = false;
}

} // namespace vc
