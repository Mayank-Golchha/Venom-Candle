#include "indicators/builtin/overlay/GexHeatmap.h"
#include "data/CandleSeries.h"
#include "utils/Log.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <map>
#include <string_view>

namespace vc {
namespace {
std::string underlyingRoot(std::string_view cacheKey)
{
    // Instrument cache keys are exchange:symbol[:id]. Some adapters include
    // a colon in exchange, so read the symbol from the end of the key.
    const auto last = cacheKey.rfind(':');
    const auto previous = last == std::string_view::npos ? std::string_view::npos
        : cacheKey.rfind(':', last - 1);
    auto symbol = cacheKey.substr(previous == std::string_view::npos ? 0 : previous + 1,
        last == std::string_view::npos ? std::string_view::npos : last - (previous + 1));
    // A key without an id is exchange:symbol; in that case the final token is
    // already the symbol. A bare symbol is also accepted.
    if (previous == std::string_view::npos && last != std::string_view::npos)
        symbol = cacheKey.substr(last + 1);
    const auto suffix = symbol.find('-');
    if (suffix != std::string_view::npos) symbol = symbol.substr(0, suffix);
    return std::string(symbol);
}
}

GexHeatmap::GexHeatmap(std::filesystem::path settingsPath) : m_settingsPath(std::move(settingsPath))
{
    addIntParam("Top N Positive GEX", &m_topPositive, 1, 50);
    addIntParam("Top N Negative GEX", &m_topNegative, 1, 50);
    addColorParam("Positive GEX Color", &m_positiveColor);
    addColorParam("Negative GEX Color", &m_negativeColor);
    addFloatParam("Opacity", &m_opacity, 0.02f, 0.85f);
    addFloatParam("Intensity", &m_intensity, 0.1f, 3.0f);
    addFloatParam("Band Height (px)", &m_thickness, 2.0f, 40.0f);
    addFloatParam("Horizontal Extension (%)", &m_extension, 10.0f, 100.0f);
    addDoubleParam("Minimum GEX Threshold", &m_minimumGex, 0.0, 1.0e15, "%.0f");
    addIntParam("Expiry Filter (0=all, 1=nearest, n=expiry index)", &m_expiryFilter, 0, 64);
    addIntParam("Refresh Period (seconds)", &m_refreshSeconds, 60, 300);
    addBoolParam("Auto Update", &m_autoUpdate);
    loadSettings();
}

void GexHeatmap::loadSettings()
{
    if (m_settingsPath.empty()) return;
    std::ifstream in(m_settingsPath);
    if (!(in >> m_topPositive >> m_topNegative
          >> m_positiveColor.r >> m_positiveColor.g >> m_positiveColor.b >> m_positiveColor.a
          >> m_negativeColor.r >> m_negativeColor.g >> m_negativeColor.b >> m_negativeColor.a
          >> m_opacity >> m_intensity >> m_thickness >> m_extension >> m_minimumGex
          >> m_expiryFilter >> m_refreshSeconds >> m_autoUpdate)) return;
    m_topPositive = std::clamp(m_topPositive, 1, 50);
    m_topNegative = std::clamp(m_topNegative, 1, 50);
    m_opacity = std::clamp(m_opacity, 0.02f, 0.85f);
    m_intensity = std::clamp(m_intensity, 0.1f, 3.0f);
    m_thickness = std::clamp(m_thickness, 2.0f, 40.0f);
    m_extension = std::clamp(m_extension, 10.0f, 100.0f);
    m_expiryFilter = std::clamp(m_expiryFilter, 0, 64);
    m_refreshSeconds = std::clamp(m_refreshSeconds, 60, 300);
}

void GexHeatmap::saveSettings() const
{
    if (m_settingsPath.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(m_settingsPath.parent_path(), ec);
    std::ofstream out(m_settingsPath, std::ios::trunc);
    if (!out) return;
    out << m_topPositive << ' ' << m_topNegative << ' '
        << m_positiveColor.r << ' ' << m_positiveColor.g << ' ' << m_positiveColor.b << ' ' << m_positiveColor.a << ' '
        << m_negativeColor.r << ' ' << m_negativeColor.g << ' ' << m_negativeColor.b << ' ' << m_negativeColor.a << ' '
        << m_opacity << ' ' << m_intensity << ' ' << m_thickness << ' ' << m_extension << ' ' << m_minimumGex << ' '
        << m_expiryFilter << ' ' << m_refreshSeconds << ' ' << m_autoUpdate << '\n';
}

void GexHeatmap::onSettingsChanged()
{
    m_topPositive = std::clamp(m_topPositive, 1, 50);
    m_topNegative = std::clamp(m_topNegative, 1, 50);
    m_opacity = std::clamp(m_opacity, 0.02f, 0.85f);
    m_intensity = std::clamp(m_intensity, 0.1f, 3.0f);
    m_thickness = std::clamp(m_thickness, 2.0f, 40.0f);
    m_extension = std::clamp(m_extension, 10.0f, 100.0f);
    m_expiryFilter = std::clamp(m_expiryFilter, 0, 64);
    m_refreshSeconds = std::clamp(m_refreshSeconds, 60, 300);
    m_invalidated = true;
    saveSettings();
}

void GexHeatmap::invalidate() noexcept
{
    m_invalidated = true;
}

void GexHeatmap::setActiveSymbol(std::string_view symbol)
{
    if (m_lastUnderlying != symbol) {
        m_lastUnderlying.assign(symbol);
        m_invalidated = true;
    }
}

void GexHeatmap::updateOptionChain(const CandleSeries& series, const OptionChain& chain,
                                  std::string_view underlying, TimestampNs now)
{
    if (!m_autoUpdate && !m_invalidated) return;
    const TimestampNs interval = static_cast<TimestampNs>(m_refreshSeconds) * 1'000'000'000LL;
    // Keep retrying briefly while the asynchronous option feed is warming up.
    // An unsuccessful attempt must not consume the user's full refresh period.
    // Option-chain fields arrive asynchronously; a short retry keeps the
    // overlay responsive without repeating full scans and logs every frame.
    constexpr TimestampNs retryInterval = 5'000'000'000LL;
    if (m_invalidated && m_lastAttempt != 0 && now - m_lastAttempt < retryInterval) return;
    if (!m_invalidated && m_lastCalculation != 0 && now - m_lastCalculation < interval) return;
    m_lastAttempt = now;
    m_invalidated = true;
    m_levels.clear();
    if (series.empty()) {
        log::info("GEX calculation: underlying=%.*s expiries=0 quotes=0 levels=0 reason=no chart candles",
            static_cast<int>(underlying.size()), underlying.data());
        return;
    }
    std::string quoteUnderlying(underlying);
    const std::string root = underlyingRoot(quoteUnderlying);
    auto expiries = chain.expiries(quoteUnderlying);
    std::size_t bestQuoteCount = 0;
    for (const auto& candidate : chain.underlyings()) {
        const std::string candidateSymbol = underlyingRoot(candidate);
        if (candidateSymbol != root) continue;
        const auto candidateExpiries = chain.expiries(candidate);
        std::size_t candidateQuotes = 0;
        for (const auto expiry : candidateExpiries)
            candidateQuotes += chain.snapshot(candidate, expiry).size();
        const bool preferNseOnTie = candidateQuotes == bestQuoteCount && candidate.starts_with("NSE:")
            && !quoteUnderlying.starts_with("NSE:");
        if (candidateQuotes > bestQuoteCount || preferNseOnTie) {
            bestQuoteCount = candidateQuotes;
            quoteUnderlying = candidate;
            expiries = candidateExpiries;
        }
    }
    if (expiries.empty()) {
        const auto availableUnderlyings = chain.underlyings();
        std::string keySample;
        const std::size_t sampleCount = std::min<std::size_t>(availableUnderlyings.size(), 6);
        for (std::size_t i = 0; i < sampleCount; ++i) {
            if (i != 0) keySample += ",";
            keySample += availableUnderlyings[i];
        }
        log::info("GEX calculation: underlying=%.*s matched=%s expiries=0 quotes=0 levels=0 available_chain_keys=%zu sample=[%s] reason=no matching option contracts",
            static_cast<int>(underlying.size()), underlying.data(), quoteUnderlying.c_str(),
            availableUnderlyings.size(), keySample.c_str());
        return;
    }

    double spot = 0.0;
    if (const auto optionSpot = chain.spot(quoteUnderlying)) spot = *optionSpot;
    if (!(spot > 0.0) && !series.empty()) spot = series[series.size() - 1].close;
    if (!(spot > 0.0)) {
        log::info("GEX calculation: underlying=%s expiries=%zu quotes=0 levels=0 reason=no valid spot",
            quoteUnderlying.c_str(), expiries.size());
        return;
    }

    expiries.erase(std::remove_if(expiries.begin(), expiries.end(), [now](TimestampNs expiry) {
        return expiry <= now;
    }), expiries.end());
    if (m_expiryFilter == 1 && expiries.size() > 1) expiries.erase(expiries.begin() + 1, expiries.end());
    else if (m_expiryFilter >= 2) {
        const auto selected = static_cast<std::size_t>(m_expiryFilter - 2);
        if (selected >= expiries.size()) expiries.clear();
        else { const auto expiry = expiries[selected]; expiries.assign(1, expiry); }
    }
    if (expiries.empty()) {
        log::info("GEX calculation: underlying=%s spot=%.4f expiries=0 quotes=0 levels=0 reason=expiry filter excluded all expiries",
            quoteUnderlying.c_str(), spot);
        return;
    }
    std::map<double, double> byStrike;
    std::map<double, double> callByStrike, putByStrike;
    std::size_t quoteCount = 0;
    std::size_t eligibleCount = 0, missingOiCount = 0, missingGammaCount = 0;
    for (const auto expiry : expiries) {
        for (const auto& quote : chain.snapshot(quoteUnderlying, expiry)) {
            ++quoteCount;
            if (!quote.openInterest || *quote.openInterest <= 0.0 || quote.contract.strikePrice <= 0.0) {
                ++missingOiCount;
                continue;
            }
            double gamma = quote.gamma.value_or(0.0);
            if (!(gamma > 0.0) && quote.impliedVolatility && *quote.impliedVolatility > 0.0) {
                const double sigma = *quote.impliedVolatility / 100.0;
                const double years = std::max(1.0 / (365.0 * 24.0 * 60.0),
                    static_cast<double>(expiry - now) / (365.0 * 86400.0 * 1.0e9));
                const double d1 = (std::log(spot / quote.contract.strikePrice) + 0.5 * sigma * sigma * years)
                    / (sigma * std::sqrt(years));
                gamma = std::exp(-0.5 * d1 * d1) / 2.5066282746310002
                    / (spot * sigma * std::sqrt(years));
            }
            if (!(gamma > 0.0) || !std::isfinite(gamma)) {
                ++missingGammaCount;
                continue;
            }
            ++eligibleCount;
            // Calls are positive and puts negative using the common signed OI convention.
            const double exposure = gamma * *quote.openInterest * 100.0 * spot * spot * 0.01;
            if (quote.contract.right == OptionRight::Call) {
                byStrike[quote.contract.strikePrice] += exposure;
                callByStrike[quote.contract.strikePrice] += exposure;
            } else {
                byStrike[quote.contract.strikePrice] -= exposure;
                putByStrike[quote.contract.strikePrice] += exposure;
            }
        }
    }
    std::vector<GexHeatmapLevel> positive, negative;
    for (const auto& [price, value] : byStrike) {
        if (std::abs(value) < m_minimumGex) continue;
        (value >= 0.0 ? positive : negative).push_back({price, value});
    }
    bool grossFallback = false;
    if (positive.empty() && negative.empty() && eligibleCount > 0) {
        // With a sparse option feed, call and put OI may be identical at each
        // strike, cancelling net GEX to zero. Keep those liquidity levels
        // visible as call-positive / put-negative until both sides populate.
        for (const auto& [price, value] : callByStrike)
            if (value >= m_minimumGex) positive.push_back({price, value});
        for (const auto& [price, value] : putByStrike)
            if (value >= m_minimumGex) negative.push_back({price, -value});
        grossFallback = !positive.empty() || !negative.empty();
    }
    const auto magnitudeDescending = [](const auto& a, const auto& b) { return std::abs(a.value) > std::abs(b.value); };
    std::sort(positive.begin(), positive.end(), magnitudeDescending);
    std::sort(negative.begin(), negative.end(), magnitudeDescending);
    if (positive.size() > static_cast<std::size_t>(m_topPositive)) positive.resize(static_cast<std::size_t>(m_topPositive));
    if (negative.size() > static_cast<std::size_t>(m_topNegative)) negative.resize(static_cast<std::size_t>(m_topNegative));
    m_levels = std::move(positive);
    m_levels.insert(m_levels.end(), negative.begin(), negative.end());
    const auto positiveCount = std::count_if(m_levels.begin(), m_levels.end(),
        [](const auto& level) { return level.value > 0.0; });
    const auto negativeCount = std::count_if(m_levels.begin(), m_levels.end(),
        [](const auto& level) { return level.value < 0.0; });
    log::info("GEX calculation: chart_underlying=%.*s matched=%s spot=%.4f expiries=%zu quotes=%zu eligible=%zu missing_oi=%zu missing_gamma=%zu levels=%zu positive=%zu negative=%zu mode=%s min_threshold=%.3g",
        static_cast<int>(underlying.size()), underlying.data(),
        quoteUnderlying.c_str(), spot, expiries.size(), quoteCount, eligibleCount,
        missingOiCount, missingGammaCount, m_levels.size(),
        positiveCount, negativeCount, grossFallback ? "gross-call-put" : "net", m_minimumGex);
    if (eligibleCount == 0) return;
    m_lastCalculation = now;
    m_invalidated = false;
}

} // namespace vc
