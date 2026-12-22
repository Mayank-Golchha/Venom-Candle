#include "core/Config.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <optional>
#include <unordered_map>

#include "utils/Log.h"
#include "utils/Math.h"

namespace vc {
namespace {

std::string trim(std::string_view text)
{
    std::size_t begin = 0;
    std::size_t end = text.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(text[begin]))) {
        ++begin;
    }
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1]))) {
        --end;
    }
    return std::string(text.substr(begin, end - begin));
}

std::string lower(std::string text)
{
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return text;
}

class IniFile {
public:
    bool load(const std::filesystem::path& path)
    {
        std::ifstream stream(path);
        if (!stream) {
            return false;
        }

        std::string section;
        std::string line;
        while (std::getline(stream, line)) {
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }

            const std::string trimmed = trim(line);
            if (trimmed.empty() || trimmed[0] == '#' || trimmed[0] == ';') {
                continue;
            }

            if (trimmed.front() == '[' && trimmed.back() == ']') {
                section = lower(trim(std::string_view(trimmed).substr(1, trimmed.size() - 2)));
                continue;
            }

            const std::size_t equals = trimmed.find('=');
            if (equals == std::string::npos) {
                continue;
            }

            const std::string key = lower(trim(std::string_view(trimmed).substr(0, equals)));
            const std::string value = trim(std::string_view(trimmed).substr(equals + 1));
            m_values[section + "." + key] = value;
        }
        return true;
    }

    [[nodiscard]] std::optional<std::string> get(const std::string& section, const std::string& key) const
    {
        const auto it = m_values.find(lower(section) + "." + lower(key));
        if (it == m_values.end()) {
            return std::nullopt;
        }
        return it->second;
    }

private:
    std::unordered_map<std::string, std::string> m_values;
};

std::optional<double> parseDouble(const std::string& text)
{
    try {
        std::size_t consumed = 0;
        const double value = std::stod(text, &consumed);
        if (consumed != text.size() || !std::isfinite(value)) {
            return std::nullopt;
        }
        return value;
    } catch (...) {
        return std::nullopt;
    }
}

std::optional<std::int64_t> parseInt(const std::string& text)
{
    std::int64_t value = 0;
    const char* begin = text.data();
    const char* end = text.data() + text.size();
    const auto result = std::from_chars(begin, end, value);
    if (result.ec != std::errc{} || result.ptr != end) {
        return std::nullopt;
    }
    return value;
}

std::optional<bool> parseBool(const std::string& text)
{
    const std::string value = lower(text);
    if (value == "1" || value == "true" || value == "yes" || value == "on") {
        return true;
    }
    if (value == "0" || value == "false" || value == "no" || value == "off") {
        return false;
    }
    return std::nullopt;
}

template <typename T>
void assignNumber(const IniFile& ini, const char* section, const char* key, T& target, T minValue, T maxValue)
{
    const auto raw = ini.get(section, key);
    if (!raw) {
        return;
    }

    if constexpr (std::is_floating_point_v<T>) {
        const auto value = parseDouble(*raw);
        if (value && std::isfinite(*value)) {
            target = static_cast<T>(clampValue(*value, static_cast<double>(minValue), static_cast<double>(maxValue)));
        } else {
            log::warn("config: ignoring invalid value for %s.%s", section, key);
        }
    } else {
        const auto value = parseInt(*raw);
        if (value) {
            if constexpr (std::is_unsigned_v<T>) {
                const auto parsed = *value < 0 ? std::uint64_t{0} : static_cast<std::uint64_t>(*value);
                target = static_cast<T>(std::clamp<std::uint64_t>(parsed,
                    static_cast<std::uint64_t>(minValue), static_cast<std::uint64_t>(maxValue)));
            } else {
                target = static_cast<T>(std::clamp<std::int64_t>(*value,
                    static_cast<std::int64_t>(minValue), static_cast<std::int64_t>(maxValue)));
            }
        } else {
            log::warn("config: ignoring invalid value for %s.%s", section, key);
        }
    }
}

void assignBool(const IniFile& ini, const char* section, const char* key, bool& target)
{
    const auto raw = ini.get(section, key);
    if (!raw) {
        return;
    }
    if (const auto value = parseBool(*raw)) {
        target = *value;
    } else {
        log::warn("config: ignoring invalid value for %s.%s", section, key);
    }
}

void assignString(const IniFile& ini, const char* section, const char* key, std::string& target)
{
    if (const auto raw = ini.get(section, key)) {
        target = *raw;
    }
}

void assignColor(const IniFile& ini, const char* section, const char* key, Color& target)
{
    if (const auto raw = ini.get(section, key)) {
        target = Color::fromHex(*raw, target);
    }
}

} // namespace

Color Color::fromHex(std::string_view text, Color fallback)
{
    std::string digits;
    for (char c : text) {
        if (c == '#' || std::isspace(static_cast<unsigned char>(c))) {
            continue;
        }
        if (!std::isxdigit(static_cast<unsigned char>(c))) {
            return fallback;
        }
        digits.push_back(c);
    }

    if (digits.size() != 6 && digits.size() != 8) {
        return fallback;
    }

    const auto component = [&digits](std::size_t offset) {
        return static_cast<float>(std::stoul(digits.substr(offset, 2), nullptr, 16)) / 255.0f;
    };

    Color color;
    color.r = component(0);
    color.g = component(2);
    color.b = component(4);
    color.a = digits.size() == 8 ? component(6) : 1.0f;
    return color;
}

AppConfig loadConfig(const std::filesystem::path& path)
{
    AppConfig config;
    IniFile ini;
    if (!ini.load(path)) {
        log::info("config: %s not found, using built-in defaults", path.string().c_str());
        return config;
    }

    assignNumber(ini, "window", "width", config.window.width, 320, 16'384);
    assignNumber(ini, "window", "height", config.window.height, 240, 16'384);
    assignString(ini, "window", "title", config.window.title);
    assignBool(ini, "window", "vsync", config.window.vsync);
    assignBool(ini, "window", "highPixelDensity", config.window.highPixelDensity);

    assignNumber(ini, "render", "framesInFlight", config.render.framesInFlight, 1u, 4u);
    assignNumber(ini, "render", "maxCandleInstances", config.render.maxCandleInstances, 256u, 1'000'000u);
    assignBool(ini, "render", "validation", config.render.enableValidation);

    assignString(ini, "chart", "symbol", config.chart.symbol);
    if (const auto raw = ini.get("chart", "timeframe")) {
        if (const auto timeframe = Timeframe::parse(*raw)) {
            config.chart.timeframe = *timeframe;
        } else {
            log::warn("config: invalid timeframe '%s', using %s", raw->c_str(), config.chart.timeframe.toString().c_str());
        }
    }
    assignNumber(ini, "chart", "maxCandles", config.chart.maxCandles, std::size_t{100}, std::size_t{50'000'000});
    assignNumber(ini, "chart", "maxQueuedTicks", config.chart.maxQueuedTicks, std::size_t{1'000}, std::size_t{100'000'000});

    assignNumber(ini, "view", "initialVisibleCandles", config.chart.view.initialVisibleCandles, 5.0, 100'000.0);
    assignNumber(ini, "view", "minPixelsPerCandle", config.chart.view.minPixelsPerCandle, 0.0001, 10.0);
    assignNumber(ini, "view", "maxPixelsPerCandle", config.chart.view.maxPixelsPerCandle, 1.0, 500.0);
    assignNumber(ini, "view", "rightMarginPixels", config.chart.view.rightMarginPixels, 0.0, 2000.0);
    assignNumber(ini, "view", "pricePaddingRatio", config.chart.view.pricePaddingRatio, 0.0, 0.5);
    assignNumber(ini, "view", "minPriceRange", config.chart.view.minPriceRange, 1e-12, 1e6);
    assignNumber(ini, "view", "lodMinPixelsPerCandle", config.chart.view.lodMinPixelsPerCandle, 0.5, 50.0);

    assignColor(ini, "style", "background", config.style.background);
    assignColor(ini, "style", "grid", config.style.grid);
    assignColor(ini, "style", "axisBackground", config.style.axisBackground);
    assignColor(ini, "style", "axisText", config.style.axisText);
    assignColor(ini, "style", "axisBorder", config.style.axisBorder);
    assignColor(ini, "style", "crosshair", config.style.crosshair);
    assignColor(ini, "style", "bullish", config.style.bullish);
    assignColor(ini, "style", "bearish", config.style.bearish);
    assignColor(ini, "style", "hudText", config.style.hudText);
    assignColor(ini, "style", "hudBackground", config.style.hudBackground);
    assignNumber(ini, "style", "bodyWidthRatio", config.style.bodyWidthRatio, 0.05f, 1.0f);
    assignNumber(ini, "style", "wickWidthPixels", config.style.wickWidthPixels, 0.5f, 12.0f);
    assignNumber(ini, "style", "minBodyHeightPixels", config.style.minBodyHeightPixels, 0.5f, 12.0f);
    assignNumber(ini, "style", "gridLineWidthPixels", config.style.gridLineWidthPixels, 0.5f, 8.0f);
    assignNumber(ini, "style", "priceAxisWidth", config.style.priceAxisWidth, 30.0f, 300.0f);
    assignNumber(ini, "style", "timeAxisHeight", config.style.timeAxisHeight, 14.0f, 120.0f);
    assignNumber(ini, "style", "minPriceLabelSpacing", config.style.minPriceLabelSpacing, 20.0f, 300.0f);
    assignNumber(ini, "style", "minTimeLabelSpacing", config.style.minTimeLabelSpacing, 30.0f, 500.0f);
    assignBool(ini, "style", "footprintEnabled", config.style.footprintEnabled);
    assignBool(ini, "style", "clusterEnabled", config.style.clusterEnabled);
    assignBool(ini, "style", "tpoEnabled", config.style.tpoEnabled);
    assignBool(ini, "style", "footprintShowPoc", config.style.footprintShowPoc);
    assignColor(ini, "style", "footprintPocColor", config.style.footprintPocColor);
    assignNumber(ini, "style", "footprintMaxLevels", config.style.footprintMaxLevels, std::uint32_t{1}, std::uint32_t{12});
    assignNumber(ini, "style", "footprintMinLevelTicks", config.style.footprintMinLevelTicks, std::uint32_t{1}, std::uint32_t{1000});
    assignNumber(ini, "style", "footprintMaxLevelTicks", config.style.footprintMaxLevelTicks, std::uint32_t{1}, std::uint32_t{1000});

    assignString(ini, "ui", "fontPath", config.ui.fontPath);
    assignNumber(ini, "ui", "fontSize", config.ui.fontSize, 8.0f, 64.0f);
    assignBool(ini, "ui", "showStats", config.ui.showStats);
    assignBool(ini, "ui", "showOhlcLegend", config.ui.showOhlcLegend);
    assignBool(ini, "ui", "showCrosshair", config.ui.showCrosshair);
    assignNumber(ini, "ui", "timezoneOffsetMinutes", config.ui.timezoneOffsetMinutes, -1'440, 1'440);

    assignBool(ini, "demo", "enabled", config.demo.enabled);
    assignNumber(ini, "demo", "historyCandles", config.demo.historyCandles, std::size_t{0}, std::size_t{2'000'000});
    assignNumber(ini, "demo", "ticksPerSecond", config.demo.ticksPerSecond, 0.0, 100'000.0);
    assignNumber(ini, "demo", "startPrice", config.demo.startPrice, 0.0001, 1e9);
    assignNumber(ini, "demo", "volatility", config.demo.volatility, 0.0, 0.2);
    assignNumber(ini, "demo", "seed", config.demo.seed, std::uint64_t{0}, std::uint64_t{0xFFFFFFFFFFFFFFFFULL});

    assignNumber(ini, "interaction", "wheelZoomSensitivity", config.interaction.wheelZoomSensitivity, 0.01, 1.5);

    if (config.chart.view.minPixelsPerCandle > config.chart.view.maxPixelsPerCandle) {
        std::swap(config.chart.view.minPixelsPerCandle, config.chart.view.maxPixelsPerCandle);
    }

    return config;
}

// ---------------------------------------------------------------------------
// saveConfig
// ---------------------------------------------------------------------------

std::string colorToHex(const Color& c)
{
    char buf[10];
    const auto clampByte = [](float v) -> unsigned {
        const int iv = static_cast<int>(v * 255.0f + 0.5f);
        return static_cast<unsigned>(std::clamp(iv, 0, 255));
    };
    std::snprintf(buf, sizeof(buf), "#%02X%02X%02X%02X",
                  clampByte(c.r), clampByte(c.g), clampByte(c.b), clampByte(c.a));
    return buf;
}

void saveConfig(const std::filesystem::path& path, const AppConfig& cfg)
{
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);

    std::ofstream out(path, std::ios::out | std::ios::trunc);
    if (!out) {
        log::warn("saveConfig: cannot write to %s", path.string().c_str());
        return;
    }

    out << "# VenomCandle configuration — auto-saved by settings panel\n\n";

    out << "[window]\n";
    out << "width  = " << cfg.window.width  << "\n";
    out << "height = " << cfg.window.height << "\n";
    out << "title  = " << cfg.window.title  << "\n";
    out << "vsync  = " << (cfg.window.vsync  ? "true" : "false") << "\n";
    out << "highPixelDensity = " << (cfg.window.highPixelDensity ? "true" : "false") << "\n\n";

    out << "[render]\n";
    out << "framesInFlight      = " << cfg.render.framesInFlight      << "\n";
    out << "maxCandleInstances  = " << cfg.render.maxCandleInstances  << "\n";
    out << "validation          = " << (cfg.render.enableValidation ? "true" : "false") << "\n\n";

    out << "[chart]\n";
    out << "symbol          = " << cfg.chart.symbol << "\n";
    out << "timeframe       = " << cfg.chart.timeframe.toString() << "\n";
    out << "maxCandles      = " << cfg.chart.maxCandles << "\n";
    out << "maxQueuedTicks  = " << cfg.chart.maxQueuedTicks << "\n\n";

    out << "[view]\n";
    out << "initialVisibleCandles  = " << cfg.chart.view.initialVisibleCandles  << "\n";
    out << "minPixelsPerCandle     = " << cfg.chart.view.minPixelsPerCandle     << "\n";
    out << "maxPixelsPerCandle     = " << cfg.chart.view.maxPixelsPerCandle     << "\n";
    out << "rightMarginPixels      = " << cfg.chart.view.rightMarginPixels      << "\n";
    out << "pricePaddingRatio      = " << cfg.chart.view.pricePaddingRatio      << "\n";
    out << "minPriceRange          = " << cfg.chart.view.minPriceRange          << "\n";
    out << "lodMinPixelsPerCandle  = " << cfg.chart.view.lodMinPixelsPerCandle  << "\n\n";

    out << "[style]\n";
    out << "background           = " << colorToHex(cfg.style.background)    << "\n";
    out << "grid                 = " << colorToHex(cfg.style.grid)           << "\n";
    out << "axisBackground       = " << colorToHex(cfg.style.axisBackground) << "\n";
    out << "axisText             = " << colorToHex(cfg.style.axisText)       << "\n";
    out << "axisBorder           = " << colorToHex(cfg.style.axisBorder)     << "\n";
    out << "crosshair            = " << colorToHex(cfg.style.crosshair)      << "\n";
    out << "bullish              = " << colorToHex(cfg.style.bullish)        << "\n";
    out << "bearish              = " << colorToHex(cfg.style.bearish)        << "\n";
    out << "hudText              = " << colorToHex(cfg.style.hudText)        << "\n";
    out << "hudBackground        = " << colorToHex(cfg.style.hudBackground)  << "\n";
    out << "bodyWidthRatio       = " << cfg.style.bodyWidthRatio       << "\n";
    out << "wickWidthPixels      = " << cfg.style.wickWidthPixels      << "\n";
    out << "minBodyHeightPixels  = " << cfg.style.minBodyHeightPixels  << "\n";
    out << "gridLineWidthPixels  = " << cfg.style.gridLineWidthPixels  << "\n";
    out << "priceAxisWidth       = " << cfg.style.priceAxisWidth       << "\n";
    out << "timeAxisHeight       = " << cfg.style.timeAxisHeight       << "\n";
    out << "minPriceLabelSpacing = " << cfg.style.minPriceLabelSpacing << "\n";
    out << "minTimeLabelSpacing  = " << cfg.style.minTimeLabelSpacing  << "\n\n";
    out << "footprintEnabled       = " << (cfg.style.footprintEnabled ? "true" : "false") << "\n";
    out << "clusterEnabled         = " << (cfg.style.clusterEnabled ? "true" : "false") << "\n";
    out << "tpoEnabled             = " << (cfg.style.tpoEnabled ? "true" : "false") << "\n";
    out << "footprintShowPoc       = " << (cfg.style.footprintShowPoc ? "true" : "false") << "\n";
    out << "footprintPocColor      = " << colorToHex(cfg.style.footprintPocColor) << "\n";
    out << "footprintMaxLevels     = " << cfg.style.footprintMaxLevels << "\n";
    out << "footprintMinLevelTicks = " << cfg.style.footprintMinLevelTicks << "\n";
    out << "footprintMaxLevelTicks = " << cfg.style.footprintMaxLevelTicks << "\n\n";

    out << "[ui]\n";
    out << "fontPath               = " << cfg.ui.fontPath               << "\n";
    out << "fontSize               = " << cfg.ui.fontSize               << "\n";
    out << "showStats              = " << (cfg.ui.showStats       ? "true" : "false") << "\n";
    out << "showOhlcLegend         = " << (cfg.ui.showOhlcLegend  ? "true" : "false") << "\n";
    out << "showCrosshair          = " << (cfg.ui.showCrosshair   ? "true" : "false") << "\n";
    out << "timezoneOffsetMinutes  = " << cfg.ui.timezoneOffsetMinutes << "\n\n";

    out << "[demo]\n";
    out << "enabled         = " << (cfg.demo.enabled ? "true" : "false") << "\n";
    out << "historyCandles  = " << cfg.demo.historyCandles  << "\n";
    out << "ticksPerSecond  = " << cfg.demo.ticksPerSecond  << "\n";
    out << "startPrice      = " << cfg.demo.startPrice      << "\n";
    out << "volatility      = " << cfg.demo.volatility      << "\n";
    out << "seed            = " << cfg.demo.seed            << "\n\n";

    out << "[interaction]\n";
    out << "wheelZoomSensitivity = " << cfg.interaction.wheelZoomSensitivity << "\n";

    log::info("saveConfig: wrote %s", path.string().c_str());
}

} // namespace vc
