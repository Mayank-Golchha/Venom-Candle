#include "internal/indicators_internal.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

namespace vc::scanner::detail {
namespace {

using Vec = std::vector<double>;
constexpr double NaN = kNaN;

void setNaN(Vec& out, std::size_t n)
{
    out.assign(n, NaN);
}

int intParam(const IndicatorInput& input, std::size_t index, int fallback)
{
    if (index >= input.params.size()) return fallback;
    const double value = input.params[index];
    if (!std::isfinite(value) || value < 1.0) return fallback;
    return static_cast<int>(value);
}

double doubleParam(const IndicatorInput& input, std::size_t index, double fallback)
{
    if (index >= input.params.size()) return fallback;
    return std::isfinite(input.params[index]) ? input.params[index] : fallback;
}

Vec sourceValues(const IndicatorInput& input, PriceSource source)
{
    Vec out(input.candles.size(), NaN);
    for (std::size_t i = 0; i < input.candles.size(); ++i) {
        const Candle& c = input.candles[i];
        double value = NaN;
        switch (source) {
        case PriceSource::Open: value = c.open; break;
        case PriceSource::High: value = c.high; break;
        case PriceSource::Low: value = c.low; break;
        case PriceSource::Close: value = c.close; break;
        case PriceSource::Volume: value = c.volume; break;
        case PriceSource::Turnover: value = c.turnover; break;
        case PriceSource::HL2: value = (c.high + c.low) * 0.5; break;
        case PriceSource::HLC3: value = (c.high + c.low + c.close) / 3.0; break;
        case PriceSource::OHLC4: value = (c.open + c.high + c.low + c.close) * 0.25; break;
        case PriceSource::Vwap:
            if (std::isfinite(c.turnover) && std::isfinite(c.volume) && c.volume > 0.0) {
                value = c.turnover / c.volume;
            }
            break;
        }
        out[i] = std::isfinite(value) ? value : NaN;
    }
    return out;
}

Vec highs(const IndicatorInput& input)
{
    Vec out(input.candles.size(), NaN);
    for (std::size_t i = 0; i < input.candles.size(); ++i) out[i] = input.candles[i].high;
    return out;
}

Vec lows(const IndicatorInput& input)
{
    Vec out(input.candles.size(), NaN);
    for (std::size_t i = 0; i < input.candles.size(); ++i) out[i] = input.candles[i].low;
    return out;
}

void sma(const Vec& in, int period, Vec& out)
{
    setNaN(out, in.size());
    if (period <= 0) return;
    double sum = 0.0;
    int nanCount = 0;
    for (std::size_t i = 0; i < in.size(); ++i) {
        if (std::isfinite(in[i])) sum += in[i];
        else ++nanCount;
        if (i >= static_cast<std::size_t>(period)) {
            const double old = in[i - static_cast<std::size_t>(period)];
            if (std::isfinite(old)) sum -= old;
            else --nanCount;
        }
        if (i + 1 >= static_cast<std::size_t>(period) && nanCount == 0) {
            out[i] = sum / static_cast<double>(period);
        }
    }
}

void emaOnSeries(const Vec& in, int period, Vec& out)
{
    setNaN(out, in.size());
    if (period <= 0) return;
    const double alpha = 2.0 / (static_cast<double>(period) + 1.0);
    double seed = 0.0;
    int count = 0;
    std::size_t seedIndex = 0;
    for (std::size_t i = 0; i < in.size(); ++i) {
        if (!std::isfinite(in[i])) {
            count = 0;
            seed = 0.0;
            continue;
        }
        seed += in[i];
        ++count;
        if (count == period) {
            seedIndex = i;
            break;
        }
    }
    if (count < period) return;
    out[seedIndex] = seed / static_cast<double>(period);
    for (std::size_t i = seedIndex + 1; i < in.size(); ++i) {
        if (!std::isfinite(in[i]) || !std::isfinite(out[i - 1])) continue;
        out[i] = alpha * in[i] + (1.0 - alpha) * out[i - 1];
    }
}

void wma(const Vec& in, int period, Vec& out)
{
    setNaN(out, in.size());
    if (period <= 0) return;
    const double denominator = static_cast<double>(period) * (period + 1) / 2.0;
    for (std::size_t i = static_cast<std::size_t>(period) - 1; i < in.size(); ++i) {
        double sum = 0.0;
        bool valid = true;
        for (int k = 0; k < period; ++k) {
            const double value = in[i - static_cast<std::size_t>(k)];
            if (!std::isfinite(value)) {
                valid = false;
                break;
            }
            sum += value * static_cast<double>(period - k);
        }
        if (valid) out[i] = sum / denominator;
    }
}

void wilderSmooth(const Vec& in, int period, Vec& out)
{
    setNaN(out, in.size());
    if (period <= 0) return;
    double sum = 0.0;
    int count = 0;
    std::size_t seedIndex = 0;
    for (std::size_t i = 0; i < in.size(); ++i) {
        if (!std::isfinite(in[i])) {
            count = 0;
            sum = 0.0;
            continue;
        }
        sum += in[i];
        ++count;
        if (count == period) {
            seedIndex = i;
            break;
        }
    }
    if (count < period) return;
    out[seedIndex] = sum / static_cast<double>(period);
    for (std::size_t i = seedIndex + 1; i < in.size(); ++i) {
        if (!std::isfinite(in[i]) || !std::isfinite(out[i - 1])) continue;
        out[i] = (out[i - 1] * (period - 1) + in[i]) / static_cast<double>(period);
    }
}

void rollingStddev(const Vec& in, int period, Vec& out, bool sample = false)
{
    setNaN(out, in.size());
    if (period <= 1) return;
    for (std::size_t i = static_cast<std::size_t>(period) - 1; i < in.size(); ++i) {
        double sum = 0.0;
        double sumSq = 0.0;
        bool valid = true;
        for (int k = 0; k < period; ++k) {
            const double value = in[i - static_cast<std::size_t>(k)];
            if (!std::isfinite(value)) {
                valid = false;
                break;
            }
            sum += value;
            sumSq += value * value;
        }
        if (!valid) continue;
        const double mean = sum / static_cast<double>(period);
        const double variance = std::max(0.0, sumSq / static_cast<double>(period) - mean * mean);
        out[i] = std::sqrt(variance * (sample ? static_cast<double>(period) / (period - 1) : 1.0));
    }
}

void trueRange(const IndicatorInput& input, Vec& out)
{
    setNaN(out, input.candles.size());
    if (input.candles.empty()) return;
    for (std::size_t i = 0; i < input.candles.size(); ++i) {
        const Candle& c = input.candles[i];
        if (!std::isfinite(c.high) || !std::isfinite(c.low)) continue;
        if (i == 0 || !std::isfinite(input.candles[i - 1].close)) {
            out[i] = c.high - c.low;
        } else {
            const double previous = input.candles[i - 1].close;
            out[i] = std::max({c.high - c.low, std::abs(c.high - previous), std::abs(c.low - previous)});
        }
    }
}

void atrSeries(const IndicatorInput& input, int period, Vec& out)
{
    Vec tr;
    trueRange(input, tr);
    wilderSmooth(tr, period, out);
}

void rsiSeries(const Vec& in, int period, Vec& out)
{
    setNaN(out, in.size());
    if (period <= 0 || in.size() <= static_cast<std::size_t>(period)) return;
    double gain = 0.0;
    double loss = 0.0;
    for (int i = 1; i <= period; ++i) {
        if (!std::isfinite(in[i]) || !std::isfinite(in[i - 1])) return;
        const double diff = in[i] - in[i - 1];
        if (diff > 0.0) gain += diff;
        else loss -= diff;
    }
    double avgGain = gain / period;
    double avgLoss = loss / period;
    out[period] = avgLoss == 0.0 ? 100.0 : 100.0 - 100.0 / (1.0 + avgGain / avgLoss);
    for (std::size_t i = static_cast<std::size_t>(period) + 1; i < in.size(); ++i) {
        if (!std::isfinite(in[i]) || !std::isfinite(in[i - 1])) continue;
        const double diff = in[i] - in[i - 1];
        const double up = diff > 0.0 ? diff : 0.0;
        const double down = diff < 0.0 ? -diff : 0.0;
        avgGain = (avgGain * (period - 1) + up) / period;
        avgLoss = (avgLoss * (period - 1) + down) / period;
        out[i] = avgLoss == 0.0 ? 100.0 : 100.0 - 100.0 / (1.0 + avgGain / avgLoss);
    }
}

void stochSeries(const IndicatorInput& input, int period, Vec& out)
{
    setNaN(out, input.candles.size());
    if (period <= 0) return;
    for (std::size_t i = static_cast<std::size_t>(period) - 1; i < input.candles.size(); ++i) {
        double high = -std::numeric_limits<double>::infinity();
        double low = std::numeric_limits<double>::infinity();
        bool valid = true;
        for (int k = 0; k < period; ++k) {
            const Candle& c = input.candles[i - static_cast<std::size_t>(k)];
            if (!std::isfinite(c.high) || !std::isfinite(c.low)) {
                valid = false;
                break;
            }
            high = std::max(high, c.high);
            low = std::min(low, c.low);
        }
        const double close = input.candles[i].close;
        if (!valid || !std::isfinite(close)) continue;
        out[i] = high == low ? 50.0 : (close - low) / (high - low) * 100.0;
    }
}

void stochSeriesFromValues(const Vec& values, int period, Vec& out)
{
    setNaN(out, values.size());
    if (period <= 0) return;
    for (std::size_t i = static_cast<std::size_t>(period) - 1; i < values.size(); ++i) {
        double high = -std::numeric_limits<double>::infinity();
        double low = std::numeric_limits<double>::infinity();
        bool valid = true;
        for (int k = 0; k < period; ++k) {
            const double value = values[i - static_cast<std::size_t>(k)];
            if (!std::isfinite(value)) {
                valid = false;
                break;
            }
            high = std::max(high, value);
            low = std::min(low, value);
        }
        if (!valid || high == low) continue;
        out[i] = (values[i] - low) / (high - low) * 100.0;
    }
}

void bollinger(const Vec& in, int period, double multiplier, Vec& upper, Vec& middle, Vec& lower)
{
    sma(in, period, middle);
    Vec deviation;
    rollingStddev(in, period, deviation);
    setNaN(upper, in.size());
    setNaN(lower, in.size());
    for (std::size_t i = 0; i < in.size(); ++i) {
        if (!std::isfinite(middle[i]) || !std::isfinite(deviation[i])) continue;
        upper[i] = middle[i] + multiplier * deviation[i];
        lower[i] = middle[i] - multiplier * deviation[i];
    }
}

double highestAt(const Vec& values, std::size_t end, int period)
{
    if (end + 1 < static_cast<std::size_t>(period)) return NaN;
    double high = -std::numeric_limits<double>::infinity();
    for (std::size_t i = end + 1 - static_cast<std::size_t>(period); i <= end; ++i) {
        if (!std::isfinite(values[i])) return NaN;
        high = std::max(high, values[i]);
    }
    return high;
}

double lowestAt(const Vec& values, std::size_t end, int period)
{
    if (end + 1 < static_cast<std::size_t>(period)) return NaN;
    double low = std::numeric_limits<double>::infinity();
    for (std::size_t i = end + 1 - static_cast<std::size_t>(period); i <= end; ++i) {
        if (!std::isfinite(values[i])) return NaN;
        low = std::min(low, values[i]);
    }
    return low;
}

bool bullish(const Candle& c)
{
    return c.isValid() && c.close >= c.open;
}

bool bearish(const Candle& c)
{
    return c.isValid() && c.close < c.open;
}

double body(const Candle& c)
{
    return std::abs(c.close - c.open);
}

double upperWick(const Candle& c)
{
    return c.high - std::max(c.open, c.close);
}

double lowerWick(const Candle& c)
{
    return std::min(c.open, c.close) - c.low;
}

void patternSeries(const IndicatorInput& input, BuiltinId id, Vec& out)
{
    setNaN(out, input.candles.size());
    const auto& candles = input.candles;
    for (std::size_t i = 0; i < candles.size(); ++i) {
        const Candle& c = candles[i];
        if (!c.isValid()) continue;
        const Candle* p = i > 0 ? &candles[i - 1] : nullptr;
        const Candle* p2 = i > 1 ? &candles[i - 2] : nullptr;
        const double range = c.high - c.low;
        const double b = body(c);
        switch (id) {
        case BuiltinId::EngulfingBull:
            if (p && bearish(*p) && bullish(c) && c.open <= p->close && c.close >= p->open) out[i] = 1.0;
            else if (p) out[i] = 0.0;
            break;
        case BuiltinId::EngulfingBear:
            if (p && bullish(*p) && bearish(c) && c.open >= p->close && c.close <= p->open) out[i] = 1.0;
            else if (p) out[i] = 0.0;
            break;
        case BuiltinId::Doji:
            out[i] = range > 0.0 && b <= range * 0.1 ? 1.0 : 0.0;
            break;
        case BuiltinId::Hammer:
            out[i] = lowerWick(c) >= b * 2.0 && upperWick(c) <= b ? 1.0 : 0.0;
            break;
        case BuiltinId::ShootingStar:
            out[i] = upperWick(c) >= b * 2.0 && lowerWick(c) <= b ? 1.0 : 0.0;
            break;
        case BuiltinId::MorningStar:
            if (p && p2 && bearish(*p2) && bullish(c) && body(*p) < body(*p2) * 0.5 &&
                c.close > (p2->open + p2->close) * 0.5) out[i] = 1.0;
            else if (p2) out[i] = 0.0;
            break;
        case BuiltinId::EveningStar:
            if (p && p2 && bullish(*p2) && bearish(c) && body(*p) < body(*p2) * 0.5 &&
                c.close < (p2->open + p2->close) * 0.5) out[i] = 1.0;
            else if (p2) out[i] = 0.0;
            break;
        case BuiltinId::InsideBar:
            if (p) out[i] = c.high <= p->high && c.low >= p->low ? 1.0 : 0.0;
            break;
        case BuiltinId::OutsideBar:
            if (p) out[i] = c.high >= p->high && c.low <= p->low ? 1.0 : 0.0;
            break;
        case BuiltinId::PinBar: {
            const bool longLower = lowerWick(c) >= b * 2.0 && upperWick(c) <= b * 0.5;
            const bool longUpper = upperWick(c) >= b * 2.0 && lowerWick(c) <= b * 0.5;
            out[i] = longLower || longUpper ? 1.0 : 0.0;
            break;
        }
        case BuiltinId::HigherHigh:
            if (p) out[i] = c.high > p->high ? 1.0 : 0.0;
            break;
        case BuiltinId::HigherLow:
            if (p) out[i] = c.low > p->low ? 1.0 : 0.0;
            break;
        case BuiltinId::LowerHigh:
            if (p) out[i] = c.high < p->high ? 1.0 : 0.0;
            break;
        case BuiltinId::LowerLow:
            if (p) out[i] = c.low < p->low ? 1.0 : 0.0;
            break;
        case BuiltinId::GapUp:
            if (p) out[i] = c.open > p->high ? 1.0 : 0.0;
            break;
        case BuiltinId::GapDown:
            if (p) out[i] = c.open < p->low ? 1.0 : 0.0;
            break;
        case BuiltinId::ReversalCandle: {
            bool reversal = false;
            if (p) {
                reversal = (bearish(*p) && bullish(c) && c.open <= p->close && c.close >= p->open) ||
                           (bullish(*p) && bearish(c) && c.open >= p->close && c.close <= p->open) ||
                           lowerWick(c) >= b * 2.0 || upperWick(c) >= b * 2.0;
            }
            out[i] = reversal ? 1.0 : 0.0;
            break;
        }
        default:
            break;
        }
    }
}

void volumeProfileAt(const IndicatorInput& input, std::size_t end, int period, int bins,
                     int kind, double& result)
{
    result = NaN;
    if (period <= 1 || bins <= 0 || end + 1 < static_cast<std::size_t>(period)) return;
    double low = std::numeric_limits<double>::infinity();
    double high = -std::numeric_limits<double>::infinity();
    for (std::size_t i = end + 1 - static_cast<std::size_t>(period); i <= end; ++i) {
        const Candle& c = input.candles[i];
        if (!c.isValid() || !std::isfinite(c.volume)) return;
        low = std::min(low, c.low);
        high = std::max(high, c.high);
    }
    if (!std::isfinite(low) || !std::isfinite(high)) return;
    if (high <= low) {
        result = low;
        return;
    }
    Vec profile(static_cast<std::size_t>(bins), 0.0);
    const double width = (high - low) / static_cast<double>(bins);
    for (std::size_t i = end + 1 - static_cast<std::size_t>(period); i <= end; ++i) {
        const Candle& c = input.candles[i];
        int first = std::clamp(static_cast<int>((c.low - low) / width), 0, bins - 1);
        int last = std::clamp(static_cast<int>((c.high - low) / width), 0, bins - 1);
        const double perBin = c.volume / static_cast<double>(last - first + 1);
        for (int b = first; b <= last; ++b) profile[static_cast<std::size_t>(b)] += perBin;
    }
    if (kind == 0) {
        std::size_t poc = 0;
        for (std::size_t i = 1; i < profile.size(); ++i) {
            if (profile[i] > profile[poc]) poc = i;
        }
        result = low + (static_cast<double>(poc) + 0.5) * width;
        return;
    }
    const double total = std::accumulate(profile.begin(), profile.end(), 0.0);
    if (total <= 0.0) return;
    Vec order(profile.size());
    std::iota(order.begin(), order.end(), 0.0);
    std::stable_sort(order.begin(), order.end(), [&](double a, double b) {
        return profile[static_cast<std::size_t>(a)] > profile[static_cast<std::size_t>(b)];
    });
    Vec included(profile.size(), 0.0);
    double accumulated = 0.0;
    for (double index : order) {
        included[static_cast<std::size_t>(index)] = 1.0;
        accumulated += profile[static_cast<std::size_t>(index)];
        if (accumulated >= total * 0.70) break;
    }
    if (kind == 1) {
        for (std::size_t i = profile.size(); i-- > 0;) {
            if (included[i] > 0.0) {
                result = low + (static_cast<double>(i) + 1.0) * width;
                return;
            }
        }
    } else {
        for (std::size_t i = 0; i < profile.size(); ++i) {
            if (included[i] > 0.0) {
                result = low + static_cast<double>(i) * width;
                return;
            }
        }
    }
}

} // namespace

void registerBuiltinIndicators(IndicatorRegistry& registry)
{
    auto add = [&](std::string name, int minArgs, int maxArgs, bool acceptsSource,
                   BuiltinId id, int variant, PriceSource defaultSource = PriceSource::Close) {
        registry.registerIndicator(std::move(name), minArgs, maxArgs, acceptsSource,
                                   [id, variant](const IndicatorInput& input, Vec& out) {
                                       computeBuiltin(id, variant, input, out);
                                   },
                                   nullptr, defaultSource);
    };

    add("sma", 1, 1, true, BuiltinId::Sma, 0);
    add("ema", 1, 1, true, BuiltinId::Ema, 0);
    add("wma", 1, 1, true, BuiltinId::Wma, 0);
    add("vwma", 1, 1, true, BuiltinId::Vwma, 0);
    add("hma", 1, 1, true, BuiltinId::Hma, 0);
    add("dema", 1, 1, true, BuiltinId::Dema, 0);
    add("tema", 1, 1, true, BuiltinId::Tema, 0);
    add("kama", 1, 1, true, BuiltinId::Kama, 0);
    add("zlema", 1, 1, true, BuiltinId::Zlema, 0);
    add("smma", 1, 1, true, BuiltinId::Smma, 0);
    add("rsi", 1, 1, true, BuiltinId::Rsi, 0);
    add("macd", 3, 3, false, BuiltinId::Macd, 0);
    add("macd_signal", 3, 3, false, BuiltinId::Macd, 1);
    add("macd_hist", 3, 3, false, BuiltinId::Macd, 2);
    add("stoch", 2, 3, false, BuiltinId::Stoch, 0);
    add("stoch_d", 2, 3, false, BuiltinId::Stoch, 1);
    add("stoch_rsi", 1, 3, false, BuiltinId::StochRsi, 0);
    add("cci", 1, 1, true, BuiltinId::Cci, 0, PriceSource::HLC3);
    add("roc", 1, 1, true, BuiltinId::Roc, 0);
    add("momentum", 1, 1, true, BuiltinId::Momentum, 0);
    add("williams_r", 1, 1, false, BuiltinId::WilliamsR, 0);
    add("adx", 1, 1, false, BuiltinId::Adx, 0);
    add("plus_di", 1, 1, false, BuiltinId::Adx, 1);
    add("minus_di", 1, 1, false, BuiltinId::Adx, 2);
    add("aroon_up", 1, 1, false, BuiltinId::Aroon, 0);
    add("aroon_down", 1, 1, false, BuiltinId::Aroon, 1);
    add("ultimate", 3, 3, false, BuiltinId::Ultimate, 0);
    add("trix", 1, 1, true, BuiltinId::Trix, 0);
    add("atr", 1, 1, false, BuiltinId::Atr, 0);
    add("atr_pct", 1, 1, false, BuiltinId::Atr, 1);
    add("bb_upper", 1, 2, true, BuiltinId::Bollinger, 0);
    add("bb_middle", 1, 2, true, BuiltinId::Bollinger, 1);
    add("bb_lower", 1, 2, true, BuiltinId::Bollinger, 2);
    add("bb_width", 1, 2, true, BuiltinId::Bollinger, 3);
    add("bb_percent", 1, 2, true, BuiltinId::Bollinger, 4);
    add("keltner_upper", 1, 2, false, BuiltinId::Keltner, 0);
    add("keltner_middle", 1, 2, false, BuiltinId::Keltner, 1);
    add("keltner_lower", 1, 2, false, BuiltinId::Keltner, 2);
    add("donchian_upper", 1, 1, false, BuiltinId::Donchian, 0);
    add("donchian_middle", 1, 1, false, BuiltinId::Donchian, 1);
    add("donchian_lower", 1, 1, false, BuiltinId::Donchian, 2);
    add("hist_vol", 1, 1, true, BuiltinId::HistVol, 0);
    add("realized_vol", 1, 1, true, BuiltinId::RealizedVol, 0);
    add("stddev", 1, 1, true, BuiltinId::Stddev, 0);
    add("squeeze", 2, 2, false, BuiltinId::Squeeze, 0);
    add("parkinson", 1, 1, false, BuiltinId::Parkinson, 0);
    add("garman_klass", 1, 1, false, BuiltinId::GarmanKlass, 0);
    add("rogers_satchell", 1, 1, false, BuiltinId::RogersSatchell, 0);
    add("obv", 0, 0, false, BuiltinId::Obv, 0);
    add("cmf", 1, 1, false, BuiltinId::Cmf, 0);
    add("mfi", 1, 1, false, BuiltinId::Mfi, 0);
    add("ad", 0, 0, false, BuiltinId::Ad, 0);
    add("force_index", 1, 1, false, BuiltinId::ForceIndex, 0);
    add("volume_osc", 2, 2, false, BuiltinId::VolumeOsc, 0);
    add("rel_volume", 1, 1, false, BuiltinId::RelVolume, 0, PriceSource::Volume);
    add("vwap", 0, 0, false, BuiltinId::Vwap, 0);
    add("anchored_vwap", 1, 1, false, BuiltinId::AnchoredVwap, 0);
    add("poc", 1, 2, false, BuiltinId::VolumeProfile, 0);
    add("vah", 1, 2, false, BuiltinId::VolumeProfile, 1);
    add("val", 1, 2, false, BuiltinId::VolumeProfile, 2);
    add("engulfing_bull", 0, 0, false, BuiltinId::EngulfingBull, 0);
    add("engulfing_bear", 0, 0, false, BuiltinId::EngulfingBear, 0);
    add("doji", 0, 0, false, BuiltinId::Doji, 0);
    add("hammer", 0, 0, false, BuiltinId::Hammer, 0);
    add("shooting_star", 0, 0, false, BuiltinId::ShootingStar, 0);
    add("morning_star", 0, 0, false, BuiltinId::MorningStar, 0);
    add("evening_star", 0, 0, false, BuiltinId::EveningStar, 0);
    add("inside_bar", 0, 0, false, BuiltinId::InsideBar, 0);
    add("outside_bar", 0, 0, false, BuiltinId::OutsideBar, 0);
    add("pin_bar", 0, 0, false, BuiltinId::PinBar, 0);
    add("higher_high", 0, 0, false, BuiltinId::HigherHigh, 0);
    add("higher_low", 0, 0, false, BuiltinId::HigherLow, 0);
    add("lower_high", 0, 0, false, BuiltinId::LowerHigh, 0);
    add("lower_low", 0, 0, false, BuiltinId::LowerLow, 0);
    add("swing_high", 1, 1, false, BuiltinId::SwingHigh, 0);
    add("swing_low", 1, 1, false, BuiltinId::SwingLow, 0);
    add("breakout", 1, 1, false, BuiltinId::Breakout, 0);
    add("breakdown", 1, 1, false, BuiltinId::Breakdown, 0);
    add("support", 1, 1, false, BuiltinId::Support, 0);
    add("resistance", 1, 1, false, BuiltinId::Resistance, 0);
    add("consecutive_bull", 0, 0, false, BuiltinId::ConsecutiveBull, 0);
    add("consecutive_bear", 0, 0, false, BuiltinId::ConsecutiveBear, 0);
    add("large_candle", 1, 1, false, BuiltinId::LargeCandle, 0);
    add("reversal_candle", 0, 0, false, BuiltinId::ReversalCandle, 0);
    add("price_compression", 1, 1, false, BuiltinId::PriceCompression, 0);
    add("price_expansion", 1, 1, false, BuiltinId::PriceExpansion, 0);
    add("gap_up", 0, 0, false, BuiltinId::GapUp, 0);
    add("gap_down", 0, 0, false, BuiltinId::GapDown, 0);
    add("highest", 1, 1, true, BuiltinId::Highest, 0);
    add("lowest", 1, 1, true, BuiltinId::Lowest, 0);
    add("sum", 1, 1, true, BuiltinId::Sum, 0);
    add("avg", 1, 1, true, BuiltinId::Avg, 0);
    add("change", 1, 1, true, BuiltinId::Change, 0);
    add("pct_change", 1, 1, true, BuiltinId::PctChange, 0);
    add("slope", 1, 1, true, BuiltinId::Slope, 0);
}

void computeBuiltin(BuiltinId id, int variant, const IndicatorInput& input, Vec& out)
{
    const std::size_t n = input.candles.size();
    setNaN(out, n);
    if (n == 0) return;

    switch (id) {
    case BuiltinId::Sma: {
        Vec src = sourceValues(input, input.source);
        sma(src, intParam(input, 0, 20), out);
        break;
    }
    case BuiltinId::Ema: {
        Vec src = sourceValues(input, input.source);
        emaOnSeries(src, intParam(input, 0, 20), out);
        break;
    }
    case BuiltinId::Wma: {
        Vec src = sourceValues(input, input.source);
        wma(src, intParam(input, 0, 20), out);
        break;
    }
    case BuiltinId::Vwma: {
        const int period = intParam(input, 0, 20);
        Vec price = sourceValues(input, input.source);
        Vec volume = sourceValues(input, PriceSource::Volume);
        for (std::size_t i = static_cast<std::size_t>(period) - 1; i < n; ++i) {
            double pv = 0.0;
            double vol = 0.0;
            bool valid = true;
            for (int k = 0; k < period; ++k) {
                const std::size_t index = i - static_cast<std::size_t>(k);
                if (!std::isfinite(price[index]) || !std::isfinite(volume[index])) {
                    valid = false;
                    break;
                }
                pv += price[index] * volume[index];
                vol += volume[index];
            }
            if (valid && vol > 0.0) out[i] = pv / vol;
        }
        break;
    }
    case BuiltinId::Hma: {
        const int period = intParam(input, 0, 20);
        Vec src = sourceValues(input, input.source);
        Vec half, full, diff;
        wma(src, std::max(1, period / 2), half);
        wma(src, period, full);
        diff.assign(n, NaN);
        for (std::size_t i = 0; i < n; ++i) {
            if (std::isfinite(half[i]) && std::isfinite(full[i])) diff[i] = 2.0 * half[i] - full[i];
        }
        wma(diff, std::max(1, static_cast<int>(std::sqrt(static_cast<double>(period)))), out);
        break;
    }
    case BuiltinId::Dema: {
        Vec src = sourceValues(input, input.source);
        const int period = intParam(input, 0, 20);
        Vec first, second;
        emaOnSeries(src, period, first);
        emaOnSeries(first, period, second);
        for (std::size_t i = 0; i < n; ++i) {
            if (std::isfinite(first[i]) && std::isfinite(second[i])) out[i] = 2.0 * first[i] - second[i];
        }
        break;
    }
    case BuiltinId::Tema: {
        Vec src = sourceValues(input, input.source);
        const int period = intParam(input, 0, 20);
        Vec first, second, third;
        emaOnSeries(src, period, first);
        emaOnSeries(first, period, second);
        emaOnSeries(second, period, third);
        for (std::size_t i = 0; i < n; ++i) {
            if (std::isfinite(first[i]) && std::isfinite(second[i]) && std::isfinite(third[i])) {
                out[i] = 3.0 * first[i] - 3.0 * second[i] + third[i];
            }
        }
        break;
    }
    case BuiltinId::Kama: {
        const int period = intParam(input, 0, 10);
        Vec src = sourceValues(input, input.source);
        if (n <= static_cast<std::size_t>(period)) break;
        double previous = src[period];
        if (!std::isfinite(previous)) break;
        out[period] = previous;
        const double fast = 2.0 / 3.0;
        const double slow = 2.0 / 31.0;
        for (std::size_t i = static_cast<std::size_t>(period) + 1; i < n; ++i) {
            if (!std::isfinite(src[i]) || !std::isfinite(src[i - static_cast<std::size_t>(period)])) continue;
            const double change = std::abs(src[i] - src[i - static_cast<std::size_t>(period)]);
            double volatility = 0.0;
            bool valid = true;
            for (std::size_t k = i - static_cast<std::size_t>(period) + 1; k <= i; ++k) {
                if (!std::isfinite(src[k]) || !std::isfinite(src[k - 1])) {
                    valid = false;
                    break;
                }
                volatility += std::abs(src[k] - src[k - 1]);
            }
            if (!valid || volatility == 0.0) continue;
            const double efficiency = change / volatility;
            const double smoothing = std::pow(efficiency * (fast - slow) + slow, 2.0);
            previous = previous + smoothing * (src[i] - previous);
            out[i] = previous;
        }
        break;
    }
    case BuiltinId::Zlema: {
        const int period = intParam(input, 0, 20);
        const int lag = std::max(0, (period - 1) / 2);
        Vec src = sourceValues(input, input.source);
        Vec deLagged(n, NaN);
        for (std::size_t i = static_cast<std::size_t>(lag); i < n; ++i) {
            if (std::isfinite(src[i]) && std::isfinite(src[i - static_cast<std::size_t>(lag)])) {
                deLagged[i] = src[i] + (src[i] - src[i - static_cast<std::size_t>(lag)]);
            }
        }
        emaOnSeries(deLagged, period, out);
        break;
    }
    case BuiltinId::Smma: {
        const int period = intParam(input, 0, 20);
        Vec src = sourceValues(input, input.source);
        setNaN(out, n);
        if (period <= 0) break;
        double seed = 0.0;
        int count = 0;
        std::size_t seedIndex = 0;
        for (std::size_t i = 0; i < n; ++i) {
            if (!std::isfinite(src[i])) {
                count = 0;
                seed = 0.0;
                continue;
            }
            seed += src[i];
            ++count;
            if (count == period) {
                seedIndex = i;
                break;
            }
        }
        if (count < period) break;
        out[seedIndex] = seed / period;
        for (std::size_t i = seedIndex + 1; i < n; ++i) {
            if (!std::isfinite(src[i]) || !std::isfinite(out[i - 1])) continue;
            out[i] = (out[i - 1] * (period - 1) + src[i]) / period;
        }
        break;
    }
    case BuiltinId::Rsi: {
        Vec src = sourceValues(input, input.source);
        rsiSeries(src, intParam(input, 0, 14), out);
        break;
    }
    case BuiltinId::Macd: {
        const int fastPeriod = intParam(input, 0, 12);
        const int slowPeriod = intParam(input, 1, 26);
        const int signalPeriod = intParam(input, 2, 9);
        Vec src = sourceValues(input, PriceSource::Close);
        Vec fast, slow, macd, signal;
        emaOnSeries(src, fastPeriod, fast);
        emaOnSeries(src, slowPeriod, slow);
        macd.assign(n, NaN);
        for (std::size_t i = 0; i < n; ++i) {
            if (std::isfinite(fast[i]) && std::isfinite(slow[i])) macd[i] = fast[i] - slow[i];
        }
        emaOnSeries(macd, signalPeriod, signal);
        for (std::size_t i = 0; i < n; ++i) {
            if (variant == 0) out[i] = macd[i];
            else if (variant == 1) out[i] = signal[i];
            else if (std::isfinite(macd[i]) && std::isfinite(signal[i])) out[i] = macd[i] - signal[i];
        }
        break;
    }
    case BuiltinId::Stoch: {
        const int period = intParam(input, 0, 14);
        const int smooth = intParam(input, 1, 3);
        Vec k;
        stochSeries(input, period, k);
        if (variant == 0) {
            out = std::move(k);
        } else {
            sma(k, smooth, out);
        }
        break;
    }
    case BuiltinId::StochRsi: {
        const int rsiPeriod = intParam(input, 0, 14);
        const int stochPeriod = intParam(input, 1, 14);
        const int smooth = intParam(input, 2, 3);
        Vec src = sourceValues(input, input.source);
        Vec rsi;
        rsiSeries(src, rsiPeriod, rsi);
        Vec k;
        stochSeriesFromValues(rsi, stochPeriod, k);
        sma(k, smooth, out);
        break;
    }
    case BuiltinId::Cci: {
        const int period = intParam(input, 0, 20);
        Vec typical = sourceValues(input, PriceSource::HLC3);
        Vec mean;
        sma(typical, period, mean);
        for (std::size_t i = static_cast<std::size_t>(period) - 1; i < n; ++i) {
            if (!std::isfinite(mean[i])) continue;
            double deviation = 0.0;
            bool valid = true;
            for (int k = 0; k < period; ++k) {
                if (!std::isfinite(typical[i - static_cast<std::size_t>(k)])) {
                    valid = false;
                    break;
                }
                deviation += std::abs(typical[i - static_cast<std::size_t>(k)] - mean[i]);
            }
            if (valid && deviation > 0.0) {
                out[i] = (typical[i] - mean[i]) / (0.015 * deviation / period);
            }
        }
        break;
    }
    case BuiltinId::Roc: {
        const int period = intParam(input, 0, 9);
        Vec src = sourceValues(input, input.source);
        for (std::size_t i = static_cast<std::size_t>(period); i < n; ++i) {
            if (std::isfinite(src[i]) && std::isfinite(src[i - static_cast<std::size_t>(period)]) &&
                src[i - static_cast<std::size_t>(period)] != 0.0) {
                out[i] = (src[i] / src[i - static_cast<std::size_t>(period)] - 1.0) * 100.0;
            }
        }
        break;
    }
    case BuiltinId::Momentum: {
        const int period = intParam(input, 0, 10);
        Vec src = sourceValues(input, input.source);
        for (std::size_t i = static_cast<std::size_t>(period); i < n; ++i) {
            if (std::isfinite(src[i]) && std::isfinite(src[i - static_cast<std::size_t>(period)])) {
                out[i] = src[i] - src[i - static_cast<std::size_t>(period)];
            }
        }
        break;
    }
    case BuiltinId::WilliamsR: {
        const int period = intParam(input, 0, 14);
        const auto highSeries = highs(input);
        const auto lowSeries = lows(input);
        for (std::size_t i = static_cast<std::size_t>(period) - 1; i < n; ++i) {
            const double high = highestAt(highSeries, i, period);
            const double low = lowestAt(lowSeries, i, period);
            const double close = input.candles[i].close;
            if (std::isfinite(high) && std::isfinite(low) && std::isfinite(close) && high != low) {
                out[i] = (high - close) / (high - low) * -100.0;
            }
        }
        break;
    }
    case BuiltinId::Adx: {
        const int period = intParam(input, 0, 14);
        Vec tr;
        trueRange(input, tr);
        Vec plusDm(n, NaN), minusDm(n, NaN);
        for (std::size_t i = 1; i < n; ++i) {
            const Candle& c = input.candles[i];
            const Candle& p = input.candles[i - 1];
            if (!c.isValid() || !p.isValid()) continue;
            const double up = c.high - p.high;
            const double down = p.low - c.low;
            plusDm[i] = (up > down && up > 0.0) ? up : 0.0;
            minusDm[i] = (down > up && down > 0.0) ? down : 0.0;
        }
        Vec trSmooth, plusSmooth, minusSmooth;
        wilderSmooth(tr, period, trSmooth);
        wilderSmooth(plusDm, period, plusSmooth);
        wilderSmooth(minusDm, period, minusSmooth);
        Vec dx(n, NaN);
        for (std::size_t i = 0; i < n; ++i) {
            if (!std::isfinite(trSmooth[i]) || trSmooth[i] <= 0.0) continue;
            const double pdi = 100.0 * plusSmooth[i] / trSmooth[i];
            const double mdi = 100.0 * minusSmooth[i] / trSmooth[i];
            if (pdi + mdi > 0.0) dx[i] = 100.0 * std::abs(pdi - mdi) / (pdi + mdi);
            if (variant == 1) out[i] = pdi;
            else if (variant == 2) out[i] = mdi;
        }
        if (variant == 0) wilderSmooth(dx, period, out);
        break;
    }
    case BuiltinId::Aroon: {
        const int period = intParam(input, 0, 25);
        const auto high = highs(input);
        const auto low = lows(input);
        for (std::size_t i = static_cast<std::size_t>(period); i < n; ++i) {
            std::size_t highIndex = i;
            std::size_t lowIndex = i;
            for (std::size_t k = i - static_cast<std::size_t>(period); k <= i; ++k) {
                if (std::isfinite(high[k]) && (!std::isfinite(high[highIndex]) || high[k] >= high[highIndex])) highIndex = k;
                if (std::isfinite(low[k]) && (!std::isfinite(low[lowIndex]) || low[k] <= low[lowIndex])) lowIndex = k;
            }
            if (variant == 0) out[i] = (static_cast<double>(period) - static_cast<double>(i - highIndex)) / period * 100.0;
            else out[i] = (static_cast<double>(period) - static_cast<double>(i - lowIndex)) / period * 100.0;
        }
        break;
    }
    case BuiltinId::Ultimate: {
        const int p1 = intParam(input, 0, 7);
        const int p2 = intParam(input, 1, 14);
        const int p3 = intParam(input, 2, 28);
        const int longest = std::max({p1, p2, p3});
        Vec bp(n, NaN), tr(n, NaN);
        for (std::size_t i = 1; i < n; ++i) {
            const Candle& c = input.candles[i];
            const Candle& p = input.candles[i - 1];
            if (!c.isValid() || !p.isValid()) continue;
            bp[i] = c.close - std::min(c.low, p.close);
            tr[i] = std::max({c.high, p.close}) - std::min({c.low, p.close});
        }
        for (std::size_t i = static_cast<std::size_t>(longest); i < n; ++i) {
            auto sumRange = [&](int period, double& b, double& t) {
                b = 0.0;
                t = 0.0;
                for (int k = 0; k < period; ++k) {
                    if (!std::isfinite(bp[i - static_cast<std::size_t>(k)]) ||
                        !std::isfinite(tr[i - static_cast<std::size_t>(k)])) return false;
                    b += bp[i - static_cast<std::size_t>(k)];
                    t += tr[i - static_cast<std::size_t>(k)];
                }
                return t > 0.0;
            };
            double b1, t1, b2, t2, b3, t3;
            if (sumRange(p1, b1, t1) && sumRange(p2, b2, t2) && sumRange(p3, b3, t3)) {
                out[i] = 100.0 * (4.0 * b1 / t1 + 2.0 * b2 / t2 + b3 / t3) / 7.0;
            }
        }
        break;
    }
    case BuiltinId::Trix: {
        const int period = intParam(input, 0, 15);
        Vec src = sourceValues(input, input.source);
        Vec first, second, third;
        emaOnSeries(src, period, first);
        emaOnSeries(first, period, second);
        emaOnSeries(second, period, third);
        for (std::size_t i = 1; i < n; ++i) {
            if (std::isfinite(third[i]) && std::isfinite(third[i - 1]) && third[i - 1] != 0.0) {
                out[i] = (third[i] / third[i - 1] - 1.0) * 100.0;
            }
        }
        break;
    }
    case BuiltinId::Atr:
    case BuiltinId::AtrPct: {
        const int period = intParam(input, 0, 14);
        Vec atr;
        atrSeries(input, period, atr);
        if (variant == 0 && id == BuiltinId::Atr) {
            out = std::move(atr);
        } else {
            for (std::size_t i = 0; i < n; ++i) {
                if (std::isfinite(atr[i]) && std::isfinite(input.candles[i].close) &&
                    input.candles[i].close != 0.0) {
                    out[i] = atr[i] / input.candles[i].close * 100.0;
                }
            }
        }
        break;
    }
    case BuiltinId::Bollinger: {
        const int period = intParam(input, 0, 20);
        const double multiplier = doubleParam(input, 1, 2.0);
        Vec src = sourceValues(input, input.source);
        Vec upper, middle, lower;
        bollinger(src, period, multiplier, upper, middle, lower);
        for (std::size_t i = 0; i < n; ++i) {
            if (variant == 0) out[i] = upper[i];
            else if (variant == 1) out[i] = middle[i];
            else if (variant == 2) out[i] = lower[i];
            else if (variant == 3 && std::isfinite(upper[i]) && std::isfinite(lower[i]) &&
                     std::isfinite(middle[i]) && middle[i] != 0.0) {
                out[i] = (upper[i] - lower[i]) / middle[i] * 100.0;
            } else if (variant == 4 && std::isfinite(upper[i]) && std::isfinite(lower[i]) &&
                       upper[i] != lower[i]) {
                out[i] = (src[i] - lower[i]) / (upper[i] - lower[i]) * 100.0;
            }
        }
        break;
    }
    case BuiltinId::Keltner: {
        const int period = intParam(input, 0, 20);
        const double multiplier = doubleParam(input, 1, 1.5);
        Vec middle, atr;
        emaOnSeries(sourceValues(input, PriceSource::Close), period, middle);
        atrSeries(input, period, atr);
        for (std::size_t i = 0; i < n; ++i) {
            if (!std::isfinite(middle[i]) || !std::isfinite(atr[i])) continue;
            if (variant == 0) out[i] = middle[i] + multiplier * atr[i];
            else if (variant == 1) out[i] = middle[i];
            else out[i] = middle[i] - multiplier * atr[i];
        }
        break;
    }
    case BuiltinId::Donchian: {
        const int period = intParam(input, 0, 20);
        const auto high = highs(input);
        const auto low = lows(input);
        for (std::size_t i = static_cast<std::size_t>(period) - 1; i < n; ++i) {
            const double h = highestAt(high, i, period);
            const double l = lowestAt(low, i, period);
            if (variant == 0) out[i] = h;
            else if (variant == 2) out[i] = l;
            else if (std::isfinite(h) && std::isfinite(l)) out[i] = (h + l) * 0.5;
        }
        break;
    }
    case BuiltinId::HistVol:
    case BuiltinId::RealizedVol: {
        const int period = intParam(input, 0, 20);
        Vec src = sourceValues(input, input.source);
        Vec returns(n, NaN);
        for (std::size_t i = 1; i < n; ++i) {
            if (std::isfinite(src[i]) && std::isfinite(src[i - 1]) && src[i - 1] > 0.0) {
                returns[i] = std::log(src[i] / src[i - 1]);
            }
        }
        if (id == BuiltinId::HistVol) {
            Vec deviation;
            rollingStddev(returns, period, deviation, true);
            for (std::size_t i = 0; i < n; ++i) {
                if (std::isfinite(deviation[i])) out[i] = deviation[i] * std::sqrt(252.0) * 100.0;
            }
        } else {
            for (std::size_t i = static_cast<std::size_t>(period); i < n; ++i) {
                double sum = 0.0;
                bool valid = true;
                for (int k = 0; k < period; ++k) {
                    if (!std::isfinite(returns[i - static_cast<std::size_t>(k)])) {
                        valid = false;
                        break;
                    }
                    sum += returns[i - static_cast<std::size_t>(k)] * returns[i - static_cast<std::size_t>(k)];
                }
                if (valid) out[i] = std::sqrt(sum) * std::sqrt(252.0) * 100.0;
            }
        }
        break;
    }
    case BuiltinId::Stddev: {
        Vec src = sourceValues(input, input.source);
        rollingStddev(src, intParam(input, 0, 20), out);
        break;
    }
    case BuiltinId::Squeeze: {
        const int bbPeriod = intParam(input, 0, 20);
        const int kcPeriod = intParam(input, 1, 20);
        Vec src = sourceValues(input, PriceSource::Close);
        Vec upper, middle, lower;
        bollinger(src, bbPeriod, 2.0, upper, middle, lower);
        Vec kcMiddle, atr;
        emaOnSeries(src, kcPeriod, kcMiddle);
        atrSeries(input, kcPeriod, atr);
        for (std::size_t i = 0; i < n; ++i) {
            if (!std::isfinite(upper[i]) || !std::isfinite(lower[i]) ||
                !std::isfinite(kcMiddle[i]) || !std::isfinite(atr[i])) continue;
            const double bbWidth = upper[i] - lower[i];
            const double kcWidth = 2.0 * 1.5 * atr[i];
            out[i] = bbWidth < kcWidth ? 1.0 : 0.0;
        }
        break;
    }
    case BuiltinId::Parkinson:
    case BuiltinId::GarmanKlass:
    case BuiltinId::RogersSatchell: {
        const int period = intParam(input, 0, 20);
        Vec values(n, NaN);
        for (std::size_t i = 0; i < n; ++i) {
            const Candle& c = input.candles[i];
            if (!c.isValid() || c.high <= 0.0 || c.low <= 0.0) continue;
            const double logHl = std::log(c.high / c.low);
            if (id == BuiltinId::Parkinson) {
                values[i] = logHl * logHl / (4.0 * std::log(2.0));
            } else if (id == BuiltinId::GarmanKlass) {
                if (c.open <= 0.0 || c.close <= 0.0) continue;
                const double logCo = std::log(c.close / c.open);
                values[i] = 0.5 * logHl * logHl - (2.0 * std::log(2.0) - 1.0) * logCo * logCo;
            } else {
                if (c.open <= 0.0 || c.close <= 0.0) continue;
                values[i] = std::log(c.high / c.close) * std::log(c.high / c.open) +
                            std::log(c.low / c.close) * std::log(c.low / c.open);
            }
        }
        for (std::size_t i = static_cast<std::size_t>(period) - 1; i < n; ++i) {
            double sum = 0.0;
            bool valid = true;
            for (int k = 0; k < period; ++k) {
                if (!std::isfinite(values[i - static_cast<std::size_t>(k)])) {
                    valid = false;
                    break;
                }
                sum += values[i - static_cast<std::size_t>(k)];
            }
            if (!valid) continue;
            const double mean = sum / period;
            if (mean >= 0.0) out[i] = std::sqrt(mean) * std::sqrt(252.0) * 100.0;
        }
        break;
    }
    case BuiltinId::Obv: {
        double obv = 0.0;
        for (std::size_t i = 0; i < n; ++i) {
            if (i > 0 && std::isfinite(input.candles[i].close) &&
                std::isfinite(input.candles[i - 1].close) &&
                std::isfinite(input.candles[i].volume)) {
                if (input.candles[i].close > input.candles[i - 1].close) obv += input.candles[i].volume;
                else if (input.candles[i].close < input.candles[i - 1].close) obv -= input.candles[i].volume;
            }
            out[i] = obv;
        }
        break;
    }
    case BuiltinId::Cmf: {
        const int period = intParam(input, 0, 20);
        Vec flow(n, NaN), volume(n, NaN);
        for (std::size_t i = 0; i < n; ++i) {
            const Candle& c = input.candles[i];
            if (!c.isValid() || !std::isfinite(c.volume)) continue;
            const double range = c.high - c.low;
            flow[i] = range > 0.0 ? ((c.close - c.low) - (c.high - c.close)) / range * c.volume : 0.0;
            volume[i] = c.volume;
        }
        for (std::size_t i = static_cast<std::size_t>(period) - 1; i < n; ++i) {
            double flowSum = 0.0;
            double volumeSum = 0.0;
            bool valid = true;
            for (int k = 0; k < period; ++k) {
                if (!std::isfinite(flow[i - static_cast<std::size_t>(k)]) ||
                    !std::isfinite(volume[i - static_cast<std::size_t>(k)])) {
                    valid = false;
                    break;
                }
                flowSum += flow[i - static_cast<std::size_t>(k)];
                volumeSum += volume[i - static_cast<std::size_t>(k)];
            }
            if (valid && volumeSum > 0.0) out[i] = flowSum / volumeSum;
        }
        break;
    }
    case BuiltinId::Mfi: {
        const int period = intParam(input, 0, 14);
        Vec typical(n, NaN), moneyFlow(n, NaN);
        for (std::size_t i = 0; i < n; ++i) {
            const Candle& c = input.candles[i];
            if (!c.isValid() || !std::isfinite(c.volume)) continue;
            typical[i] = (c.high + c.low + c.close) / 3.0;
            moneyFlow[i] = typical[i] * c.volume;
        }
        for (std::size_t i = static_cast<std::size_t>(period); i < n; ++i) {
            double positive = 0.0;
            double negative = 0.0;
            bool valid = true;
            for (int k = 0; k < period; ++k) {
                const std::size_t index = i - static_cast<std::size_t>(k);
                if (!std::isfinite(typical[index]) || !std::isfinite(moneyFlow[index]) ||
                    !std::isfinite(typical[index - 1])) {
                    valid = false;
                    break;
                }
                if (typical[index] > typical[index - 1]) positive += moneyFlow[index];
                else if (typical[index] < typical[index - 1]) negative += moneyFlow[index];
            }
            if (!valid) continue;
            if (negative == 0.0) out[i] = 100.0;
            else if (positive == 0.0) out[i] = 0.0;
            else out[i] = 100.0 - 100.0 / (1.0 + positive / negative);
        }
        break;
    }
    case BuiltinId::Ad: {
        double ad = 0.0;
        for (std::size_t i = 0; i < n; ++i) {
            const Candle& c = input.candles[i];
            if (c.isValid() && std::isfinite(c.volume) && c.high != c.low) {
                ad += ((c.close - c.low) - (c.high - c.close)) / (c.high - c.low) * c.volume;
            }
            out[i] = ad;
        }
        break;
    }
    case BuiltinId::ForceIndex: {
        const int period = intParam(input, 0, 13);
        Vec raw(n, NaN);
        for (std::size_t i = 1; i < n; ++i) {
            if (std::isfinite(input.candles[i].close) && std::isfinite(input.candles[i - 1].close) &&
                std::isfinite(input.candles[i].volume)) {
                raw[i] = (input.candles[i].close - input.candles[i - 1].close) * input.candles[i].volume;
            }
        }
        emaOnSeries(raw, period, out);
        break;
    }
    case BuiltinId::VolumeOsc: {
        const int shortPeriod = intParam(input, 0, 5);
        const int longPeriod = intParam(input, 1, 20);
        Vec volume = sourceValues(input, PriceSource::Volume);
        Vec shortEma, longEma;
        emaOnSeries(volume, shortPeriod, shortEma);
        emaOnSeries(volume, longPeriod, longEma);
        for (std::size_t i = 0; i < n; ++i) {
            if (std::isfinite(shortEma[i]) && std::isfinite(longEma[i]) && longEma[i] != 0.0) {
                out[i] = (shortEma[i] - longEma[i]) / longEma[i] * 100.0;
            }
        }
        break;
    }
    case BuiltinId::RelVolume: {
        const int period = intParam(input, 0, 20);
        Vec volume = sourceValues(input, PriceSource::Volume);
        Vec average;
        sma(volume, period, average);
        for (std::size_t i = 1; i < n; ++i) {
            if (std::isfinite(volume[i]) && std::isfinite(average[i - 1]) && average[i - 1] > 0.0) {
                out[i] = volume[i] / average[i - 1];
            }
        }
        break;
    }
    case BuiltinId::Vwap: {
        double pv = 0.0;
        double volumeSum = 0.0;
        for (std::size_t i = 0; i < n; ++i) {
            const Candle& c = input.candles[i];
            if (!c.isValid() || !std::isfinite(c.volume)) continue;
            const double typical = (c.high + c.low + c.close) / 3.0;
            pv += typical * c.volume;
            volumeSum += c.volume;
            if (volumeSum > 0.0) out[i] = pv / volumeSum;
        }
        break;
    }
    case BuiltinId::AnchoredVwap: {
        const int period = intParam(input, 0, 20);
        for (std::size_t i = 0; i < n; ++i) {
            const std::size_t begin = i + 1 > static_cast<std::size_t>(period)
                                          ? i + 1 - static_cast<std::size_t>(period)
                                          : 0;
            double pv = 0.0;
            double volumeSum = 0.0;
            bool valid = true;
            for (std::size_t k = begin; k <= i; ++k) {
                const Candle& c = input.candles[k];
                if (!c.isValid() || !std::isfinite(c.volume)) {
                    valid = false;
                    break;
                }
                pv += (c.high + c.low + c.close) / 3.0 * c.volume;
                volumeSum += c.volume;
            }
            if (valid && volumeSum > 0.0) out[i] = pv / volumeSum;
        }
        break;
    }
    case BuiltinId::VolumeProfile: {
        const int period = intParam(input, 0, 20);
        const int bins = intParam(input, 1, 24);
        for (std::size_t i = static_cast<std::size_t>(period) - 1; i < n; ++i) {
            double value = NaN;
            volumeProfileAt(input, i, period, bins, variant, value);
            out[i] = value;
        }
        break;
    }
    case BuiltinId::EngulfingBull:
    case BuiltinId::EngulfingBear:
    case BuiltinId::Doji:
    case BuiltinId::Hammer:
    case BuiltinId::ShootingStar:
    case BuiltinId::MorningStar:
    case BuiltinId::EveningStar:
    case BuiltinId::InsideBar:
    case BuiltinId::OutsideBar:
    case BuiltinId::PinBar:
    case BuiltinId::HigherHigh:
    case BuiltinId::HigherLow:
    case BuiltinId::LowerHigh:
    case BuiltinId::LowerLow:
    case BuiltinId::GapUp:
    case BuiltinId::GapDown:
    case BuiltinId::ReversalCandle:
        patternSeries(input, id, out);
        break;
    case BuiltinId::SwingHigh:
    case BuiltinId::SwingLow: {
        const int period = intParam(input, 0, 20);
        const auto high = highs(input);
        const auto low = lows(input);
        for (std::size_t i = static_cast<std::size_t>(period) - 1; i < n; ++i) {
            if (id == BuiltinId::SwingHigh) {
                const double h = highestAt(high, i, period);
                out[i] = std::isfinite(h) && high[i] == h ? 1.0 : 0.0;
            } else {
                const double l = lowestAt(low, i, period);
                out[i] = std::isfinite(l) && low[i] == l ? 1.0 : 0.0;
            }
        }
        break;
    }
    case BuiltinId::Breakout:
    case BuiltinId::Breakdown:
    case BuiltinId::Support:
    case BuiltinId::Resistance: {
        const int period = intParam(input, 0, 20);
        const auto high = highs(input);
        const auto low = lows(input);
        for (std::size_t i = static_cast<std::size_t>(period); i < n; ++i) {
            if (id == BuiltinId::Support) {
                out[i] = lowestAt(low, i, period);
            } else if (id == BuiltinId::Resistance) {
                out[i] = highestAt(high, i, period);
            } else {
                const double h = highestAt(high, i - 1, period);
                const double l = lowestAt(low, i - 1, period);
                const double close = input.candles[i].close;
                if (std::isfinite(close)) {
                    if (id == BuiltinId::Breakout && std::isfinite(h)) out[i] = close > h ? 1.0 : 0.0;
                    if (id == BuiltinId::Breakdown && std::isfinite(l)) out[i] = close < l ? 1.0 : 0.0;
                }
            }
        }
        break;
    }
    case BuiltinId::ConsecutiveBull:
    case BuiltinId::ConsecutiveBear: {
        int count = 0;
        for (std::size_t i = 0; i < n; ++i) {
            const Candle& c = input.candles[i];
            if (!c.isValid()) {
                count = 0;
                out[i] = 0.0;
                continue;
            }
            if ((id == BuiltinId::ConsecutiveBull && bullish(c)) ||
                (id == BuiltinId::ConsecutiveBear && bearish(c))) {
                ++count;
            } else {
                count = 0;
            }
            out[i] = static_cast<double>(count);
        }
        break;
    }
    case BuiltinId::LargeCandle:
    case BuiltinId::PriceCompression:
    case BuiltinId::PriceExpansion: {
        const int period = intParam(input, 0, 20);
        for (std::size_t i = static_cast<std::size_t>(period); i < n; ++i) {
            double sum = 0.0;
            bool valid = true;
            for (int k = 1; k <= period; ++k) {
                const Candle& c = input.candles[i - static_cast<std::size_t>(k)];
                if (!c.isValid()) {
                    valid = false;
                    break;
                }
                sum += c.high - c.low;
            }
            if (!valid || !input.candles[i].isValid()) continue;
            const double averageRange = sum / period;
            const double range = input.candles[i].high - input.candles[i].low;
            if (id == BuiltinId::LargeCandle) out[i] = range > averageRange * 1.5 ? 1.0 : 0.0;
            else if (id == BuiltinId::PriceCompression) out[i] = range < averageRange * 0.5 ? 1.0 : 0.0;
            else out[i] = range > averageRange * 1.5 ? 1.0 : 0.0;
        }
        break;
    }
    case BuiltinId::Highest:
    case BuiltinId::Lowest:
    case BuiltinId::Sum:
    case BuiltinId::Avg: {
        const int period = intParam(input, 0, 20);
        Vec src = sourceValues(input, input.source);
        for (std::size_t i = static_cast<std::size_t>(period) - 1; i < n; ++i) {
            double sum = 0.0;
            double high = -std::numeric_limits<double>::infinity();
            double low = std::numeric_limits<double>::infinity();
            bool valid = true;
            for (int k = 0; k < period; ++k) {
                const double value = src[i - static_cast<std::size_t>(k)];
                if (!std::isfinite(value)) {
                    valid = false;
                    break;
                }
                sum += value;
                high = std::max(high, value);
                low = std::min(low, value);
            }
            if (!valid) continue;
            if (id == BuiltinId::Highest) out[i] = high;
            else if (id == BuiltinId::Lowest) out[i] = low;
            else if (id == BuiltinId::Sum) out[i] = sum;
            else out[i] = sum / period;
        }
        break;
    }
    case BuiltinId::Change:
    case BuiltinId::PctChange: {
        const int period = intParam(input, 0, 1);
        Vec src = sourceValues(input, input.source);
        for (std::size_t i = static_cast<std::size_t>(period); i < n; ++i) {
            const double previous = src[i - static_cast<std::size_t>(period)];
            if (!std::isfinite(src[i]) || !std::isfinite(previous)) continue;
            if (id == BuiltinId::Change) out[i] = src[i] - previous;
            else if (previous != 0.0) out[i] = (src[i] / previous - 1.0) * 100.0;
        }
        break;
    }
    case BuiltinId::Slope: {
        const int period = intParam(input, 0, 20);
        Vec src = sourceValues(input, input.source);
        const double xMean = (period - 1) * 0.5;
        double xVariance = 0.0;
        for (int k = 0; k < period; ++k) {
            const double dx = k - xMean;
            xVariance += dx * dx;
        }
        for (std::size_t i = static_cast<std::size_t>(period) - 1; i < n; ++i) {
            const std::size_t begin = i + 1 - static_cast<std::size_t>(period);
            double yMean = 0.0;
            bool valid = true;
            for (int k = 0; k < period; ++k) {
                const double value = src[begin + static_cast<std::size_t>(k)];
                if (!std::isfinite(value)) {
                    valid = false;
                    break;
                }
                yMean += value;
            }
            if (!valid) continue;
            yMean /= period;
            double covariance = 0.0;
            for (int k = 0; k < period; ++k) {
                const double dx = k - xMean;
                const double dy = src[begin + static_cast<std::size_t>(k)] - yMean;
                covariance += dx * dy;
            }
            if (xVariance > 0.0) out[i] = covariance / xVariance;
        }
        break;
    }
    }
}

} // namespace vc::scanner::detail

