#include "indicators/ml/LorentzianCore.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <deque>
#include <limits>
#include <vector>

namespace vc::ml::lc {
static std::vector<double> ema(const std::vector<double>& v, int n) {
    std::vector<double> out(v.size(), NaN);
    const double a = 2.0 / (n + 1);
    double prev = NaN;
    for (size_t i = 0; i < v.size(); ++i) {
        if (isnan_(v[i])) continue;
        prev = isnan_(prev) ? v[i] : a * v[i] + (1 - a) * prev;
        out[i] = prev;
    }
    return out;
}

// Wilder RMA, seeded with SMA of first n valid values (as in Pine ta.rma)
static std::vector<double> rma(const std::vector<double>& v, int n) {
    std::vector<double> out(v.size(), NaN);
    double sum = 0, prev = NaN;
    int cnt = 0;
    for (size_t i = 0; i < v.size(); ++i) {
        if (isnan_(v[i])) continue;
        if (isnan_(prev)) {
            sum += v[i];
            if (++cnt == n) { prev = sum / n; out[i] = prev; }
        } else {
            prev = (prev * (n - 1) + v[i]) / n;
            out[i] = prev;
        }
    }
    return out;
}

static std::vector<double> sma(const std::vector<double>& v, int n) {
    std::vector<double> out(v.size(), NaN);
    double sum = 0;
    int nanCount = 0;
    auto add = [&](double x, int sign) {
        if (isnan_(x)) nanCount += sign; else sum += sign * x;
    };
    for (size_t i = 0; i < v.size(); ++i) {
        add(v[i], +1);
        if (i >= (size_t)n) add(v[i - n], -1);
        if (i + 1 >= (size_t)n && nanCount == 0) out[i] = sum / n;
    }
    return out;
}

static std::vector<double> rsi(const std::vector<double>& src, int n) {
    std::vector<double> up(src.size(), NaN), dn(src.size(), NaN);
    for (size_t i = 1; i < src.size(); ++i) {
        double ch = src[i] - src[i - 1];
        up[i] = std::max(ch, 0.0);
        dn[i] = std::max(-ch, 0.0);
    }
    auto u = rma(up, n), d = rma(dn, n);
    std::vector<double> out(src.size(), NaN);
    for (size_t i = 0; i < src.size(); ++i) {
        if (isnan_(u[i]) || isnan_(d[i])) continue;
        out[i] = (d[i] == 0) ? 100.0 : 100.0 - 100.0 / (1.0 + u[i] / d[i]);
    }
    return out;
}

static std::vector<double> cci(const std::vector<double>& src, int n) {
    auto m = sma(src, n);
    std::vector<double> out(src.size(), NaN);
    for (size_t i = n - 1; i < src.size(); ++i) {
        double dev = 0;
        for (int k = 0; k < n; ++k) dev += std::fabs(src[i - k] - m[i]);
        dev /= n;
        out[i] = (dev == 0) ? 0.0 : (src[i] - m[i]) / (0.015 * dev);
    }
    return out;
}

// Running (history-so-far) min/max normalisation to [0,1]  (Pine: normalize())
static std::vector<double> normalizeRunning(const std::vector<double>& v) {
    std::vector<double> out(v.size(), NaN);
    double hmin = 1e10, hmax = -1e10;
    for (size_t i = 0; i < v.size(); ++i) {
        if (isnan_(v[i])) continue;
        hmin = std::min(hmin, v[i]);
        hmax = std::max(hmax, v[i]);
        out[i] = (v[i] - hmin) / std::max(hmax - hmin, 1e-10);
    }
    return out;
}

// ADX in [0,100]
static std::vector<double> adx(const std::vector<Bar>& b, int len) {
    const size_t N = b.size();
    std::vector<double> dx(N, NaN);
    double sTR = 0, sP = 0, sM = 0;
    for (size_t i = 1; i < N; ++i) {
        double tr = std::max({b[i].high - b[i].low, std::fabs(b[i].high - b[i - 1].close),
                              std::fabs(b[i].low - b[i - 1].close)});
        double up = b[i].high - b[i - 1].high, dn = b[i - 1].low - b[i].low;
        double dmP = (up > dn) ? std::max(up, 0.0) : 0.0;
        double dmM = (dn > up) ? std::max(dn, 0.0) : 0.0;
        sTR = sTR - sTR / len + tr;
        sP = sP - sP / len + dmP;
        sM = sM - sM / len + dmM;
        if (sTR == 0) continue;
        double dip = sP / sTR * 100, din = sM / sTR * 100;
        double s = dip + din;
        dx[i] = (s == 0) ? 0.0 : std::fabs(dip - din) / s * 100;
    }
    return rma(dx, len);
}

static std::vector<double> trueRange(const std::vector<Bar>& b) {
    std::vector<double> tr(b.size());
    for (size_t i = 0; i < b.size(); ++i) {
        tr[i] = (i == 0) ? b[i].high - b[i].low
                         : std::max({b[i].high - b[i].low, std::fabs(b[i].high - b[i - 1].close),
                                     std::fabs(b[i].low - b[i - 1].close)});
    }
    return tr;
}

// ---------------------------------------------------------------- features
static std::vector<double> makeFeature(const std::vector<Bar>& b, const Settings::Feature& f) {
    const size_t N = b.size();
    std::vector<double> close(N), hlc3(N);
    for (size_t i = 0; i < N; ++i) {
        close[i] = b[i].close;
        hlc3[i] = (b[i].high + b[i].low + b[i].close) / 3.0;
    }
    switch (f.type) {
        case Settings::RSI: {
            auto r = ema(rsi(close, f.a), f.b);
            for (auto& x : r) if (!isnan_(x)) x /= 100.0;
            return r;
        }
        case Settings::WT: {
            auto e1 = ema(hlc3, f.a);
            std::vector<double> absd(N);
            for (size_t i = 0; i < N; ++i) absd[i] = std::fabs(hlc3[i] - e1[i]);
            auto e2 = ema(absd, f.a);
            std::vector<double> ci(N, NaN);
            for (size_t i = 0; i < N; ++i)
                if (e2[i] != 0) ci[i] = (hlc3[i] - e1[i]) / (0.015 * e2[i]);
            auto wt1 = ema(ci, f.b);
            auto wt2 = sma(wt1, 4);
            std::vector<double> diff(N, NaN);
            for (size_t i = 0; i < N; ++i)
                if (!isnan_(wt1[i]) && !isnan_(wt2[i])) diff[i] = wt1[i] - wt2[i];
            return normalizeRunning(diff);
        }
        case Settings::CCI:
            return normalizeRunning(ema(cci(close, f.a), f.b));
        case Settings::ADX: {
            auto a = adx(b, f.a);
            for (auto& x : a) if (!isnan_(x)) x /= 100.0;
            return a;
        }
    }
    return {};
}

// ---------------------------------------------------------------- filters
static std::vector<bool> volatilityFilter(const std::vector<Bar>& b, int recent = 1, int hist = 10) {
    auto tr = trueRange(b);
    auto r = rma(tr, recent), h = rma(tr, hist);
    std::vector<bool> out(b.size(), false);
    for (size_t i = 0; i < b.size(); ++i)
        out[i] = !isnan_(h[i]) && !isnan_(r[i]) && r[i] > h[i];
    return out;
}

// Kalman-like "regime" filter (klmf) based on ohlc4 slope
static std::vector<bool> regimeFilter(const std::vector<Bar>& b, double threshold) {
    const size_t N = b.size();
    std::vector<double> slope(N, 0.0);
    double v1 = 0, v2 = 0, klmf = 0, prevKlmf = 0;
    for (size_t i = 0; i < N; ++i) {
        double src = (b[i].open + b[i].high + b[i].low + b[i].close) / 4.0;
        double psrc = (i == 0) ? src : (b[i - 1].open + b[i - 1].high + b[i - 1].low + b[i - 1].close) / 4.0;
        v1 = 0.2 * (src - psrc) + 0.8 * v1;
        v2 = 0.1 * (b[i].high - b[i].low) + 0.8 * v2;
        double omega = (v2 == 0) ? 0 : std::fabs(v1 / v2);
        double alpha = (-omega * omega + std::sqrt(std::pow(omega, 4) + 16 * omega * omega)) / 8.0;
        klmf = alpha * src + (1 - alpha) * klmf;
        slope[i] = (i == 0) ? 0.0 : std::fabs(klmf - prevKlmf);
        prevKlmf = klmf;
    }
    auto avg = ema(slope, 200);
    std::vector<bool> out(N, false);
    for (size_t i = 0; i < N; ++i)
        out[i] = avg[i] > 0 && (slope[i] - avg[i]) / avg[i] >= threshold;
    return out;
}

static std::vector<bool> adxFilter(const std::vector<Bar>& b, double thr) {
    auto a = adx(b, 14);
    std::vector<bool> out(b.size(), false);
    for (size_t i = 0; i < b.size(); ++i) out[i] = !isnan_(a[i]) && a[i] > thr;
    return out;
}

// Rational-quadratic Nadaraya-Watson estimate at bar t (uses closes[t], closes[t-1], ...)
static double rationalQuadratic(const std::vector<Bar>& b, size_t t, double h, double r, int x) {
    double num = 0, den = 0;
    for (int i = 0; i <= x + 1; ++i) {
        if ((size_t)i > t) break;
        double w = std::pow(1.0 + (double(i) * i) / (h * h * 2.0 * r), -r);
        num += b[t - i].close * w;
        den += w;
    }
    return den == 0 ? NaN : num / den;
}

// ---------------------------------------------------------------- classifier
// Lorentzian distance: sum_i log(1 + |a_i - b_i|)
static inline double lorentzian(const std::vector<std::vector<double>>& F, size_t a, size_t b) {
    double d = 0;
    for (const auto& f : F) d += std::log(1.0 + std::fabs(f[a] - f[b]));
    return d;
}

std::vector<Result> run(const std::vector<Bar>& bars, const Settings& s) {
    const size_t N = bars.size();
    std::vector<Result> res(N);
    if (N == 0) return res;

    // Features and filters
    std::vector<std::vector<double>> F;
    for (auto& f : s.features) F.push_back(makeFeature(bars, f));
    auto volF = volatilityFilter(bars);
    auto regF = regimeFilter(bars, s.regimeThreshold);
    auto adxF = adxFilter(bars, s.adxThreshold);

    // Training labels: direction of close[j+H] relative to close[j].
    // NOTE: this is the one convention worth cross-checking against the Pine source.
    const int H = s.labelHorizon;
    std::vector<int> label(N, NEUTRAL);
    for (size_t j = 0; j + H < N; ++j) {
        if (bars[j + H].close > bars[j].close) label[j] = LONG;
        else if (bars[j + H].close < bars[j].close) label[j] = SHORT;
    }

    auto featuresValid = [&](size_t i) {
        for (auto& f : F) if (isnan_(f[i])) return false;
        return true;
    };

    int prevSignal = NEUTRAL;
    std::vector<double> kern(N, NaN);

    for (size_t t = 0; t < N; ++t) {
        kern[t] = rationalQuadratic(bars, t, s.kernelLookback, s.kernelRelWeight, s.kernelStartAtBar);

        Result& r = res[t];
        r.kernel = kern[t];

        bool filter = true;
        if (s.useVolatilityFilter) filter = filter && volF[t];
        if (s.useRegimeFilter) filter = filter && regF[t];
        if (s.useAdxFilter) filter = filter && adxF[t];
        r.filterPass = filter;

        double prediction = 0;
        if (featuresValid(t) && t >= (size_t)H) {
            // Usable training samples: j <= t-H (label must be known), within maxBarsBack
            long last = (long)t - H;
            long first = std::max(0L, last - (s.maxBarsBack - 1));
            std::vector<double> dists;
            std::vector<int> preds;
            double lastDistance = -1.0;
            for (long j = first; j <= last; ++j) {
                if (!featuresValid(j)) continue;
                long i = j - first;  // position inside the window (oldest = 0)
                double d = lorentzian(F, t, j);
                // Chronological spacing: skip every 4th sample (i % 4 == 0)
                if (d >= lastDistance && (i % 4) != 0) {
                    lastDistance = d;
                    dists.push_back(d);
                    preds.push_back(label[j]);
                    if ((int)preds.size() > s.neighborsCount) {
                        lastDistance = dists[(size_t)std::lround(s.neighborsCount * 3.0 / 4.0)];
                        dists.erase(dists.begin());
                        preds.erase(preds.begin());
                    }
                }
            }
            for (int p : preds) prediction += p;
        }
        r.prediction = prediction;

        int signal = prevSignal;
        if (prediction > 0 && filter) signal = LONG;
        else if (prediction < 0 && filter) signal = SHORT;
        r.signal = signal;

        // Kernel direction filter (rate of change of the kernel estimate)
        bool bullish = true, bearish = true;
        if (s.useKernelFilter && t > 0 && !isnan_(kern[t]) && !isnan_(kern[t - 1])) {
            bullish = kern[t] > kern[t - 1];
            bearish = kern[t] < kern[t - 1];
        }
        r.startLong = (signal == LONG && prevSignal != LONG) && bullish;
        r.startShort = (signal == SHORT && prevSignal != SHORT) && bearish;
        prevSignal = signal;
    }
    return res;
}

} // namespace vc::ml::lc

namespace vc::ml::lc {
namespace {

class EmaState {
public:
    explicit EmaState(int length = 1) : m_alpha(2.0 / (std::max(length, 1) + 1.0)) {}
    double push(double value) {
        if (isnan_(value)) return NaN;
        m_previous = isnan_(m_previous) ? value : m_alpha * value + (1.0 - m_alpha) * m_previous;
        return m_previous;
    }
private:
    double m_alpha = 1.0;
    double m_previous = NaN;
};

class RmaState {
public:
    explicit RmaState(int length = 1) : m_length(std::max(length, 1)) {}
    double push(double value) {
        if (isnan_(value)) return NaN;
        if (isnan_(m_previous)) {
            m_seedSum += value;
            if (++m_seedCount == m_length) m_previous = m_seedSum / m_length;
        } else {
            m_previous = (m_previous * (m_length - 1) + value) / m_length;
        }
        return m_previous;
    }
private:
    int m_length = 1;
    int m_seedCount = 0;
    double m_seedSum = 0.0;
    double m_previous = NaN;
};

class SmaState {
public:
    explicit SmaState(int length = 1) : m_length(static_cast<std::size_t>(std::max(length, 1))) {}
    double push(double value) {
        m_values.push_back(value);
        if (isnan_(value)) ++m_nanCount;
        else m_sum += value;
        if (m_values.size() > m_length) {
            const double removed = m_values.front();
            m_values.pop_front();
            if (isnan_(removed)) --m_nanCount;
            else m_sum -= removed;
        }
        return m_values.size() == m_length && m_nanCount == 0
            ? m_sum / static_cast<double>(m_length) : NaN;
    }
private:
    std::size_t m_length = 1;
    std::deque<double> m_values;
    std::size_t m_nanCount = 0;
    double m_sum = 0.0;
};

class AdxState {
public:
    explicit AdxState(int length) : m_length(std::max(length, 1)), m_dxRma(m_length) {}
    double push(const Bar& current, const Bar* previous) {
        double dx = NaN;
        if (previous) {
            const double tr = std::max({current.high - current.low,
                std::fabs(current.high - previous->close), std::fabs(current.low - previous->close)});
            const double up = current.high - previous->high;
            const double down = previous->low - current.low;
            const double dmP = up > down ? std::max(up, 0.0) : 0.0;
            const double dmM = down > up ? std::max(down, 0.0) : 0.0;
            m_smoothedTr = m_smoothedTr - m_smoothedTr / m_length + tr;
            m_smoothedPlus = m_smoothedPlus - m_smoothedPlus / m_length + dmP;
            m_smoothedMinus = m_smoothedMinus - m_smoothedMinus / m_length + dmM;
            if (m_smoothedTr != 0.0) {
                const double dip = m_smoothedPlus / m_smoothedTr * 100.0;
                const double din = m_smoothedMinus / m_smoothedTr * 100.0;
                const double sum = dip + din;
                dx = sum == 0.0 ? 0.0 : std::fabs(dip - din) / sum * 100.0;
            }
        }
        return m_dxRma.push(dx);
    }
private:
    double m_length = 1.0;
    double m_smoothedTr = 0.0, m_smoothedPlus = 0.0, m_smoothedMinus = 0.0;
    RmaState m_dxRma;
};

class FeatureState {
public:
    explicit FeatureState(Settings::Feature feature)
        : m_feature(feature), m_up(feature.a), m_down(feature.a),
          m_emaA(feature.type == Settings::WT ? feature.a : feature.b),
          m_emaB(feature.a), m_emaC(feature.b), m_sma(feature.type == Settings::WT ? 4 : feature.a),
          m_adx(feature.a)
    {
        m_cciCloses.reserve(static_cast<std::size_t>(std::max(feature.a, 1)));
    }

    double push(const Bar& bar, const Bar* previous) {
        switch (m_feature.type) {
        case Settings::RSI: {
            const double change = previous ? bar.close - previous->close : NaN;
            const double up = previous ? std::max(change, 0.0) : NaN;
            const double down = previous ? std::max(-change, 0.0) : NaN;
            const double avgUp = m_up.push(up);
            const double avgDown = m_down.push(down);
            double value = NaN;
            if (!isnan_(avgUp) && !isnan_(avgDown))
                value = avgDown == 0.0 ? 100.0 : 100.0 - 100.0 / (1.0 + avgUp / avgDown);
            const double smoothed = m_emaA.push(value);
            return isnan_(smoothed) ? NaN : smoothed / 100.0;
        }
        case Settings::WT: {
            const double hlc3 = (bar.high + bar.low + bar.close) / 3.0;
            const double e1 = m_emaA.push(hlc3);
            const double e2 = m_emaB.push(std::fabs(hlc3 - e1));
            const double ci = e2 != 0.0 ? (hlc3 - e1) / (0.015 * e2) : NaN;
            const double wt1 = m_emaC.push(ci);
            const double wt2 = m_sma.push(wt1);
            const double diff = !isnan_(wt1) && !isnan_(wt2) ? wt1 - wt2 : NaN;
            return normalize(diff);
        }
        case Settings::CCI: {
            const double mean = m_sma.push(bar.close);
            m_cciCloses.push_back(bar.close);
            if (m_cciCloses.size() > static_cast<std::size_t>(m_feature.a)) m_cciCloses.erase(m_cciCloses.begin());
            double cciValue = NaN;
            if (m_cciCloses.size() == static_cast<std::size_t>(m_feature.a)) {
                double deviation = 0.0;
                for (const double close : m_cciCloses) deviation += std::fabs(close - mean);
                deviation /= static_cast<double>(m_feature.a);
                cciValue = deviation == 0.0 ? 0.0 : (bar.close - mean) / (0.015 * deviation);
            }
            return normalize(m_emaA.push(cciValue));
        }
        case Settings::ADX: {
            const double value = m_adx.push(bar, previous);
            return isnan_(value) ? NaN : value / 100.0;
        }
        }
        return NaN;
    }
private:
    double normalize(double value) {
        if (isnan_(value)) return NaN;
        m_min = std::min(m_min, value);
        m_max = std::max(m_max, value);
        return (value - m_min) / std::max(m_max - m_min, 1e-10);
    }

    Settings::Feature m_feature;
    RmaState m_up, m_down;
    EmaState m_emaA, m_emaB, m_emaC;
    SmaState m_sma;
    AdxState m_adx;
    std::vector<double> m_cciCloses;
    double m_min = 1e10, m_max = -1e10;
};

} // namespace

struct Incremental::Impl {
    struct Sample { std::vector<double> features; int label = NEUTRAL; };

    explicit Impl(Settings value) : settings(std::move(value)), volatilityAverage(10),
        regimeAverage(200), adxFilter(14) {
        featureStates.reserve(settings.features.size());
        for (const auto& feature : settings.features) featureStates.emplace_back(feature);
    }

    Result push(const Bar& bar, bool calculate = true) {
        const std::size_t index = candleBars.size();
        const Bar* previous = index == 0 ? nullptr : &candleBars.back();

        if (index >= static_cast<std::size_t>(std::max(settings.labelHorizon, 0))) {
            const std::size_t labelIndex = index - static_cast<std::size_t>(settings.labelHorizon);
            if (bar.close > candleBars[labelIndex].close) samples[labelIndex].label = LONG;
            else if (bar.close < candleBars[labelIndex].close) samples[labelIndex].label = SHORT;
        }

        std::vector<double> featureValues;
        featureValues.reserve(featureStates.size());
        for (auto& feature : featureStates) featureValues.push_back(feature.push(bar, previous));
        bool featuresValid = true;
        for (const double value : featureValues) if (isnan_(value)) { featuresValid = false; break; }

        const double tr = previous
            ? std::max({bar.high - bar.low, std::fabs(bar.high - previous->close),
                        std::fabs(bar.low - previous->close)})
            : bar.high - bar.low;
        const double recentTr = volatilityRecent.push(tr);
        const double historicalTr = volatilityAverage.push(tr);
        const bool volatilityPass = !isnan_(recentTr) && !isnan_(historicalTr) && recentTr > historicalTr;

        const double src = (bar.open + bar.high + bar.low + bar.close) / 4.0;
        const double previousSrc = previous
            ? (previous->open + previous->high + previous->low + previous->close) / 4.0 : src;
        v1 = 0.2 * (src - previousSrc) + 0.8 * v1;
        v2 = 0.1 * (bar.high - bar.low) + 0.8 * v2;
        const double omega = v2 == 0.0 ? 0.0 : std::fabs(v1 / v2);
        const double alpha = (-omega * omega + std::sqrt(std::pow(omega, 4) + 16.0 * omega * omega)) / 8.0;
        const double klmf = alpha * src + (1.0 - alpha) * previousKlmf;
        const double slope = previous ? std::fabs(klmf - previousKlmf) : 0.0;
        previousKlmf = klmf;
        const double avgSlope = regimeAverage.push(slope);
        const bool regimePass = avgSlope > 0.0 && (slope - avgSlope) / avgSlope >= settings.regimeThreshold;
        const double adxValue = adxFilter.push(bar, previous);
        const bool adxPass = !isnan_(adxValue) && adxValue > settings.adxThreshold;
        const bool filter = (!settings.useVolatilityFilter || volatilityPass) &&
            (!settings.useRegimeFilter || regimePass) && (!settings.useAdxFilter || adxPass);

        candleBars.push_back(bar);
        samples.push_back({std::move(featureValues), NEUTRAL});
        if (!calculate) return {};
        const double kernel = kernelEstimate(candleBars, settings);
        Result result;
        result.kernel = kernel;
        result.filterPass = filter;
        double prediction = 0.0;
        const int horizon = std::max(settings.labelHorizon, 0);
        if (featuresValid && index >= static_cast<std::size_t>(horizon)) {
            const long last = static_cast<long>(index) - horizon;
            const long first = std::max(0L, last - (std::max(settings.maxBarsBack, 1) - 1));
            std::vector<double> distances;
            std::vector<int> predictions;
            double lastDistance = -1.0;
            for (long j = first; j <= last; ++j) {
                const auto& sampleFeatures = samples[static_cast<std::size_t>(j)].features;
                bool sampleValid = true;
                for (const double value : sampleFeatures) if (isnan_(value)) { sampleValid = false; break; }
                if (!sampleValid) continue;
                double distance = 0.0;
                for (std::size_t f = 0; f < featureStates.size(); ++f)
                    distance += std::log(1.0 + std::fabs(samples[index].features[f] - sampleFeatures[f]));
                const long chronologicalIndex = j - first;
                if (distance >= lastDistance && (chronologicalIndex % 4) != 0) {
                    lastDistance = distance;
                    distances.push_back(distance);
                    predictions.push_back(samples[static_cast<std::size_t>(j)].label);
                    if (static_cast<int>(predictions.size()) > settings.neighborsCount) {
                        const auto pivot = static_cast<std::size_t>(std::lround(settings.neighborsCount * 3.0 / 4.0));
                        lastDistance = distances[pivot];
                        distances.erase(distances.begin());
                        predictions.erase(predictions.begin());
                    }
                }
            }
            for (const int label : predictions) prediction += label;
        }
        result.prediction = prediction;
        int signal = results.empty() ? NEUTRAL : results.back().signal;
        if (prediction > 0.0 && filter) signal = LONG;
        else if (prediction < 0.0 && filter) signal = SHORT;
        result.signal = signal;
        bool bullish = true, bearish = true;
        if (settings.useKernelFilter && index > 0 && !isnan_(kernel) && !isnan_(results.back().kernel)) {
            bullish = kernel > results.back().kernel;
            bearish = kernel < results.back().kernel;
        }
        const int previousSignal = results.empty() ? NEUTRAL : results.back().signal;
        result.startLong = signal == LONG && previousSignal != LONG && bullish;
        result.startShort = signal == SHORT && previousSignal != SHORT && bearish;
        results.push_back(result);
        return result;
    }

    static double kernelEstimate(const std::vector<Bar>& bars, const Settings& settings) {
        const std::size_t t = bars.size() - 1;
        double numerator = 0.0, denominator = 0.0;
        for (int i = 0; i <= settings.kernelStartAtBar + 1; ++i) {
            if (static_cast<std::size_t>(i) > t) break;
            const double weight = std::pow(1.0 + (static_cast<double>(i) * i) /
                (settings.kernelLookback * settings.kernelLookback * 2.0 * settings.kernelRelWeight),
                -settings.kernelRelWeight);
            numerator += bars[t - static_cast<std::size_t>(i)].close * weight;
            denominator += weight;
        }
        return denominator == 0.0 ? NaN : numerator / denominator;
    }

    Settings settings;
    std::vector<Bar> candleBars;
    std::vector<Sample> samples;
    std::vector<Result> results;
    std::vector<FeatureState> featureStates;
    RmaState volatilityRecent{1}, volatilityAverage;
    EmaState regimeAverage;
    AdxState adxFilter;
    double v1 = 0.0, v2 = 0.0, previousKlmf = 0.0;
};

Incremental::Incremental(Settings settings) : m_impl(std::make_unique<Impl>(std::move(settings))) {}
Incremental::~Incremental() = default;

void Incremental::reset(const std::vector<Bar>& bars)
{
    reset(bars, m_impl->settings);
}

void Incremental::reset(const std::vector<Bar>& bars, Settings settings)
{
    m_impl = std::make_unique<Impl>(settings);
    for (const auto& bar : bars) m_impl->push(bar, false);
    m_impl->results = run(bars, settings);
}

Result Incremental::append(const Bar& bar) { return m_impl->push(bar); }
const std::vector<Bar>& Incremental::bars() const noexcept { return m_impl->candleBars; }
const std::vector<Result>& Incremental::results() const noexcept { return m_impl->results; }

} // namespace vc::ml::lc
