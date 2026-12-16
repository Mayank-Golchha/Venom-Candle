#include "indicators/builtin/overlay/OURegime.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <vector>

#include "data/CandleSeries.h"

namespace vc {
namespace {
constexpr double kSqrt2 = 1.4142135623730951;
double normalCdf(double x) { return 0.5 * std::erfc(-x / kSqrt2); }
}

OURegime::OURegime()
{
    addIntParam("Anchor (0 EMA, 1 VWAP)", &m_anchorMode, 0, 1);
    addIntParam("EMA length", &m_emaLength, 2, 2000);
    addIntParam("Timeframe multiplier", &m_timeframeMultiplier, 1, 12);
    addIntParam("OU fit window", &m_ouWindow, 50, 2000);
    addIntParam("Forecast horizon", &m_horizon, 1, 100);
    addIntParam("Signal cooldown", &m_cooldown, 0, 500);
    addFloatParam("Signal probability", &m_probability, 0.50f, 0.95f, "%.2f");
    addFloatParam("Minimum deviation (sigma)", &m_zMin, 0.5f, 5.0f, "%.1f");
    addFloatParam("Estimated cost (bps)", &m_costBps, 0.0f, 100.0f, "%.1f");
}

void OURegime::onSettingsChanged()
{
    m_anchorMode = std::clamp(m_anchorMode, 0, 1);
    m_emaLength = std::clamp(m_emaLength, 2, 2000);
    m_timeframeMultiplier = std::clamp(m_timeframeMultiplier, 1, 12);
    m_ouWindow = std::clamp(m_ouWindow, 50, 2000);
    m_horizon = std::clamp(m_horizon, 1, 100);
    m_cooldown = std::clamp(m_cooldown, 0, 500);
    m_probability = std::clamp(m_probability, 0.50f, 0.95f);
    m_zMin = std::clamp(m_zMin, 0.5f, 5.0f);
    m_costBps = std::clamp(m_costBps, 0.0f, 100.0f);
}

std::string OURegime::legendLabel(const CandleSeries&) const
{
    char text[96];
    std::snprintf(text, sizeof(text), "OU %s(%d) x%d", m_anchorMode ? "VWAP" : "EMA",
                  m_emaLength, m_timeframeMultiplier);
    return text;
}

void OURegime::computeAll(const CandleSeries& series)
{
    m_pendingLines.clear(); m_pendingBands.clear(); m_pendingMarkers.clear();
    if (series.size() < 60) return;

    // Aggregate groups of chart bars for higher-timeframe calculations, and
    // retain the base-chart index so all output remains aligned to candles.
    struct Bar { std::size_t index; TimestampNs time; double close, high, low, volume, typical; };
    std::vector<Bar> bars;
    bars.reserve((series.size() + static_cast<std::size_t>(m_timeframeMultiplier) - 1)
                 / static_cast<std::size_t>(m_timeframeMultiplier));
    for (std::size_t i = 0; i < series.size();) {
        const std::size_t end = std::min(series.size(), i + static_cast<std::size_t>(m_timeframeMultiplier));
        double volume = 0.0, pv = 0.0, high = series[i].high, low = series[i].low;
        for (std::size_t j = i; j < end; ++j) {
            volume += std::max(0.0, series[j].volume);
            pv += ((series[j].high + series[j].low + series[j].close) / 3.0)
                * std::max(0.0, series[j].volume);
            high = std::max(high, series[j].high); low = std::min(low, series[j].low);
        }
        const auto& last = series[end - 1];
        bars.push_back({end - 1, last.openTime, last.close, high, low, volume,
                        volume > 0.0 ? pv / volume : last.close});
        i = end;
    }
    const std::size_t n = bars.size();
    if (n < static_cast<std::size_t>(m_ouWindow + 5)) return;
    std::vector<double> logp(n), anchor(n), deviation(n), probabilityLong(n, 0.0), probabilityShort(n, 0.0);
    std::vector<double> returns(n, 0.0);
    constexpr TimestampNs dayNs = 86'400'000'000'000LL;
    double ema = 0.0, sessionPv = 0.0, sessionVol = 0.0;
    TimestampNs day = std::numeric_limits<TimestampNs>::min();
    const double alpha = 2.0 / (static_cast<double>(m_emaLength) + 1.0);
    for (std::size_t i = 0; i < n; ++i) {
        logp[i] = std::log(std::max(bars[i].close, 1e-12));
        if (i) returns[i] = logp[i] - logp[i - 1];
        TimestampNs thisDay = bars[i].time / dayNs;
        if (bars[i].time < 0 && bars[i].time % dayNs) --thisDay;
        if (thisDay != day) { day = thisDay; sessionPv = sessionVol = 0.0; }
        sessionPv += bars[i].typical * bars[i].volume; sessionVol += bars[i].volume;
        if (i == 0) ema = logp[i]; else ema += alpha * (logp[i] - ema);
        anchor[i] = m_anchorMode ? std::log(std::max(sessionVol > 0 ? sessionPv / sessionVol : bars[i].close, 1e-12)) : ema;
        deviation[i] = logp[i] - anchor[i];
    }

    IndicatorLine equilibrium; equilibrium.color = {0.08f, 0.40f, 0.82f, 0.95f}; equilibrium.lineWidth = 1.2f; equilibrium.label = "OU equilibrium";
    IndicatorBand one; one.fillColor = {0.48f, 0.25f, 0.72f, 0.05f}; one.upperColor = one.lowerColor = {0.48f, 0.25f, 0.72f, 0.65f};
    IndicatorBand two; two.fillColor = {0.48f, 0.25f, 0.72f, 0.025f}; two.upperColor = two.lowerColor = {0.48f, 0.25f, 0.72f, 0.42f};
    std::size_t lastSignal = 0; bool hadSignal = false;
    const std::size_t win = static_cast<std::size_t>(m_ouWindow);
    for (std::size_t i = win; i < n; ++i) {
        double mx = 0, my = 0;
        for (std::size_t j = i - win + 1; j <= i; ++j) { mx += deviation[j - 1]; my += deviation[j]; }
        mx /= static_cast<double>(win); my /= static_cast<double>(win);
        double cov = 0, var = 0;
        for (std::size_t j = i - win + 1; j <= i; ++j) { const double x = deviation[j - 1] - mx; cov += x * (deviation[j] - my); var += x * x; }
        if (var <= 1e-18) continue;
        const double b = cov / var;
        if (!(b > 0.0 && b < 0.9999)) continue;
        const double a = my - b * mx;
        double residualVar = 0.0;
        for (std::size_t j = i - win + 1; j <= i; ++j) { const double e = deviation[j] - (a + b * deviation[j - 1]); residualVar += e * e; }
        residualVar /= static_cast<double>(win);
        const double kappa = -std::log(b), halfLife = std::log(2.0) / kappa;
        const double se = std::sqrt(std::max(residualVar, 1e-18) / (win * (var / win)));
        const double tMr = (b - 1.0) / std::max(se, 1e-12);
        const double mu = a / (1.0 - b);
        const double eqSigma = std::sqrt(std::max(residualVar / (1.0 - b * b), 1e-18));
        const double center = std::exp(anchor[i] + mu);
        equilibrium.points.push_back({bars[i].index, center});
        one.upper.push_back({bars[i].index, center * std::exp(eqSigma)});
        one.lower.push_back({bars[i].index, center * std::exp(-eqSigma)});
        two.upper.push_back({bars[i].index, center * std::exp(2.0 * eqSigma)});
        two.lower.push_back({bars[i].index, center * std::exp(-2.0 * eqSigma)});
        const double z = (deviation[i] - mu) / eqSigma;

        const double meanH = mu + (deviation[i] - mu) * std::pow(b, m_horizon);
        const double sdH = std::max(eqSigma * std::sqrt(1.0 - std::pow(b, 2 * m_horizon)), 1e-9);
        const double drift = meanH - deviation[i], cost = static_cast<double>(m_costBps) / 10000.0;
        probabilityLong[i] = 1.0 - normalCdf((cost - drift) / sdH);
        probabilityShort[i] = normalCdf((-cost - drift) / sdH);
        double path = 0.0;
        const std::size_t erStart = i > 30 ? i - 30 : 0;
        for (std::size_t j = erStart + 1; j <= i; ++j) path += std::abs(returns[j]);
        const double efficiency = path > 0.0 ? std::abs(logp[i] - logp[erStart]) / path : 1.0;
        constexpr std::size_t q = 6, vrWindow = 100;
        double oneMean = 0.0, qMean = 0.0;
        const std::size_t vrStart = i > vrWindow ? i - vrWindow : q;
        std::size_t samples = 0;
        for (std::size_t j = vrStart + q; j <= i; ++j) {
            double qReturn = 0.0;
            for (std::size_t k = j - q + 1; k <= j; ++k) qReturn += returns[k];
            oneMean += returns[j] * returns[j];
            qMean += qReturn * qReturn;
            ++samples;
        }
        const double varianceRatio = samples && oneMean > 0.0
            ? (qMean / static_cast<double>(samples)) / (static_cast<double>(q) * oneMean / static_cast<double>(samples))
            : 1.0;
        const bool mr = tMr < -2.0 && halfLife >= 2.0 && halfLife <= 40.0
                     && varianceRatio < 0.95 && efficiency < 0.30;
        // Suppress long runs of identical conditions; a signal is emitted only
        // when the model is ready and the selected probability clears threshold.
        const bool cooldownOk = !hadSignal || i - lastSignal >= static_cast<std::size_t>(m_cooldown);
        if (mr && cooldownOk && std::abs(z) >= m_zMin) {
            if (z < 0.0 && probabilityLong[i] >= m_probability) {
                m_pendingMarkers.push_back({bars[i].index, bars[i].low, {0.0f, 0.82f, 0.32f, 1.0f}, true});
                lastSignal = i; hadSignal = true;
            } else if (z > 0.0 && probabilityShort[i] >= m_probability) {
                m_pendingMarkers.push_back({bars[i].index, bars[i].high, {0.90f, 0.12f, 0.16f, 1.0f}, false});
                lastSignal = i; hadSignal = true;
            }
        }
    }
    if (!equilibrium.points.empty()) m_pendingLines.push_back(std::move(equilibrium));
    if (!one.upper.empty()) { m_pendingBands.push_back(std::move(one)); m_pendingBands.push_back(std::move(two)); }
}

bool OURegime::computeIncremental(const CandleSeries& series, std::size_t) { computeAll(series); return true; }

} // namespace vc
