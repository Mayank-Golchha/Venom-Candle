#include "venom/scanner/indicators.h"

#include "internal/indicators_internal.h"

#include <algorithm>
#include <cctype>

namespace vc::scanner {
namespace {

std::string normalize(std::string_view name)
{
    std::string out(name);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

} // namespace

IndicatorRegistry::IndicatorRegistry()
{
    detail::registerBuiltinIndicators(*this);
}

bool IndicatorRegistry::registerIndicator(std::string name,
                                          int minArgs,
                                          int maxArgs,
                                          bool acceptsSource,
                                          IndicatorComputeFn compute,
                                          std::string* error,
                                          PriceSource defaultSource)
{
    if (name.empty()) {
        if (error) *error = "indicator name must not be empty";
        return false;
    }
    if (minArgs < 0 || maxArgs < minArgs) {
        if (error) *error = "invalid argument range for indicator " + name;
        return false;
    }
    if (!compute) {
        if (error) *error = "indicator " + name + " has no compute function";
        return false;
    }
    std::string key = normalize(name);
    IndicatorSpec spec;
    spec.name = std::move(key);
    spec.minArgs = minArgs;
    spec.maxArgs = maxArgs;
    spec.acceptsSource = acceptsSource;
    spec.defaultSource = defaultSource;
    spec.compute = std::move(compute);
    std::lock_guard lock(m_mutex);
    m_specs[spec.name] = std::move(spec);
    return true;
}

const IndicatorSpec* IndicatorRegistry::find(std::string_view name) const
{
    std::lock_guard lock(m_mutex);
    auto it = m_specs.find(normalize(name));
    return it == m_specs.end() ? nullptr : &it->second;
}

std::vector<std::string> IndicatorRegistry::names() const
{
    std::lock_guard lock(m_mutex);
    std::vector<std::string> out;
    out.reserve(m_specs.size());
    for (const auto& [name, spec] : m_specs) out.push_back(name);
    std::sort(out.begin(), out.end());
    return out;
}

std::size_t IndicatorRegistry::size() const
{
    std::lock_guard lock(m_mutex);
    return m_specs.size();
}

Result<std::vector<double>> IndicatorRegistry::compute(std::string_view name,
                                                       std::span<const Candle> candles,
                                                       std::span<const double> params,
                                                       PriceSource source) const
{
    IndicatorSpec spec;
    {
        std::lock_guard lock(m_mutex);
        auto it = m_specs.find(normalize(name));
        if (it == m_specs.end()) return std::string("unknown indicator: " + std::string(name));
        spec = it->second;
    }
    const int count = static_cast<int>(params.size());
    if (count < spec.minArgs || count > spec.maxArgs) {
        return "indicator " + std::string(name) + " expects between " +
               std::to_string(spec.minArgs) + " and " + std::to_string(spec.maxArgs) +
               " numeric arguments";
    }
    std::vector<double> out;
    out.reserve(candles.size());
    IndicatorInput input;
    input.candles = candles;
    input.params = params;
    input.source = source;
    input.offset = 0;
    spec.compute(input, out);
    if (out.size() < candles.size()) out.resize(candles.size(), kNaN);
    return out;
}

bool IndicatorEngine::registerIndicator(std::string name,
                                        int minArgs,
                                        int maxArgs,
                                        bool acceptsSource,
                                        IndicatorComputeFn compute,
                                        std::string* error,
                                        PriceSource defaultSource)
{
    return m_registry.registerIndicator(std::move(name), minArgs, maxArgs, acceptsSource,
                                        std::move(compute), error, defaultSource);
}

bool IndicatorEngine::has(std::string_view name) const
{
    return m_registry.find(name) != nullptr;
}

const IndicatorSpec* IndicatorEngine::find(std::string_view name) const
{
    return m_registry.find(name);
}

std::vector<std::string> IndicatorEngine::names() const
{
    return m_registry.names();
}

Result<std::vector<double>> IndicatorEngine::compute(std::string_view name,
                                                     std::span<const Candle> candles,
                                                     std::span<const double> params,
                                                     PriceSource source) const
{
    return m_registry.compute(name, candles, params, source);
}

Value IndicatorEngine::latest(std::string_view name,
                              std::span<const Candle> candles,
                              std::span<const double> params,
                              PriceSource source,
                              int offset) const
{
    auto result = compute(name, candles, params, source);
    if (!result) return Value::missing();
    const auto& values = result.value();
    if (offset < 0 || static_cast<std::size_t>(offset) >= values.size()) return Value::missing();
    const double value = values[values.size() - 1 - static_cast<std::size_t>(offset)];
    return std::isfinite(value) ? Value::of(value) : Value::missing();
}

std::vector<std::string_view> builtinIndicatorNames()
{
    static const std::vector<std::string_view> names = {
        "sma", "ema", "wma", "vwma", "hma", "dema", "tema", "kama", "zlema", "smma",
        "rsi", "macd", "macd_signal", "macd_hist", "stoch", "stoch_d", "stoch_rsi",
        "cci", "roc", "momentum", "williams_r", "adx", "plus_di", "minus_di",
        "aroon_up", "aroon_down", "ultimate", "trix", "atr", "atr_pct",
        "bb_upper", "bb_middle", "bb_lower", "bb_width", "bb_percent",
        "keltner_upper", "keltner_middle", "keltner_lower",
        "donchian_upper", "donchian_middle", "donchian_lower", "hist_vol",
        "realized_vol", "stddev", "squeeze", "parkinson", "garman_klass",
        "rogers_satchell", "obv", "cmf", "mfi", "ad", "force_index", "volume_osc",
        "rel_volume", "vwap", "anchored_vwap", "poc", "vah", "val",
        "engulfing_bull", "engulfing_bear", "doji", "hammer", "shooting_star",
        "morning_star", "evening_star", "inside_bar", "outside_bar", "pin_bar",
        "higher_high", "higher_low", "lower_high", "lower_low", "swing_high",
        "swing_low", "breakout", "breakdown", "support", "resistance",
        "consecutive_bull", "consecutive_bear", "large_candle", "reversal_candle",
        "price_compression", "price_expansion", "gap_up", "gap_down",
        "highest", "lowest", "sum", "avg", "change", "pct_change", "slope"
    };
    return names;
}

} // namespace vc::scanner
