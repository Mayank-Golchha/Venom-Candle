#pragma once

#include "venom/scanner/result.h"
#include "venom/scanner/types.h"

#include <cstdint>
#include <functional>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace vc::scanner {

enum class PriceSource : std::uint8_t {
    Open = 0,
    High,
    Low,
    Close,
    Volume,
    Turnover,
    HL2,
    HLC3,
    OHLC4,
    Vwap
};

struct IndicatorInput {
    std::span<const Candle> candles;
    std::span<const double> params;
    PriceSource source = PriceSource::Close;
    Timeframe timeframe = Timeframe::Day1;
    int offset = 0; // output offset requested by the expression, informational
};

// Implementations must append one value per input candle. Warm-up entries are
// NaN. Missing inputs must produce NaN, never zero.
using IndicatorComputeFn = std::function<void(const IndicatorInput&, std::vector<double>& out)>;

struct IndicatorSpec {
    std::string name;
    int minArgs = 0;
    int maxArgs = 0;
    bool acceptsSource = true;
    PriceSource defaultSource = PriceSource::Close;
    IndicatorComputeFn compute;
};

class IndicatorRegistry {
public:
    IndicatorRegistry();

    bool registerIndicator(std::string name,
                           int minArgs,
                           int maxArgs,
                           bool acceptsSource,
                           IndicatorComputeFn compute,
                           std::string* error = nullptr,
                           PriceSource defaultSource = PriceSource::Close);

    [[nodiscard]] const IndicatorSpec* find(std::string_view name) const;
    [[nodiscard]] std::vector<std::string> names() const;
    [[nodiscard]] std::size_t size() const;

    [[nodiscard]] Result<std::vector<double>> compute(std::string_view name,
                                                      std::span<const Candle> candles,
                                                      std::span<const double> params = {},
                                                      PriceSource source = PriceSource::Close) const;

private:
    mutable std::mutex m_mutex;
    std::unordered_map<std::string, IndicatorSpec> m_specs;
};

// Reusable technical indicator engine. The scanner uses it for every
// expression call and users can call it directly.
class IndicatorEngine {
public:
    IndicatorEngine() = default;

    bool registerIndicator(std::string name,
                           int minArgs,
                           int maxArgs,
                           bool acceptsSource,
                           IndicatorComputeFn compute,
                           std::string* error = nullptr,
                           PriceSource defaultSource = PriceSource::Close);
    [[nodiscard]] bool has(std::string_view name) const;
    [[nodiscard]] const IndicatorSpec* find(std::string_view name) const;
    [[nodiscard]] std::vector<std::string> names() const;

    [[nodiscard]] Result<std::vector<double>> compute(std::string_view name,
                                                      std::span<const Candle> candles,
                                                      std::span<const double> params = {},
                                                      PriceSource source = PriceSource::Close) const;

    [[nodiscard]] Value latest(std::string_view name,
                               std::span<const Candle> candles,
                               std::span<const double> params = {},
                               PriceSource source = PriceSource::Close,
                               int offset = 0) const;

    [[nodiscard]] IndicatorRegistry& registry() noexcept { return m_registry; }
    [[nodiscard]] const IndicatorRegistry& registry() const noexcept { return m_registry; }

private:
    IndicatorRegistry m_registry;
};

// Built-in indicator names, useful for documentation and UI autocomplete.
[[nodiscard]] std::vector<std::string_view> builtinIndicatorNames();

} // namespace vc::scanner
