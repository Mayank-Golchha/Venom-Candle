#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

#include "data/Timeframe.h"

namespace vc {

struct Color {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;

    // Accepts "#RRGGBB" and "#RRGGBBAA" (the leading '#' is optional).
    static Color fromHex(std::string_view text, Color fallback);
};

struct WindowConfig {
    int width = 1600;
    int height = 900;
    std::string title = "VenomCandle";
    bool vsync = true;
    bool highPixelDensity = true;
    bool startHidden = false;
    bool startMaximized = true;
    bool customTitleBar = false;
};

struct RenderConfig {
    std::uint32_t framesInFlight = 2;
    std::uint32_t maxCandleInstances = 16'384;
    bool enableValidation = false;
};

struct ChartViewConfig {
    double initialVisibleCandles = 180.0;
    double minPixelsPerCandle = 0.02;
    double maxPixelsPerCandle = 256.0;
    double rightMarginPixels = 90.0;
    double pricePaddingRatio = 0.08;
    double minPriceRange = 1e-6;
    double lodMinPixelsPerCandle = 2.0;
};

struct ChartConfig {
    std::string symbol = "DEMO";
    Timeframe timeframe = Timeframe::minutes(1);
    std::size_t maxCandles = 2'000'000;
    std::size_t maxQueuedTicks = 4'000'000;
    ChartViewConfig view;
};

struct ChartStyle {
    Color background{0.075f, 0.078f, 0.086f, 1.0f};
    Color grid{0.160f, 0.165f, 0.176f, 1.0f};
    Color axisBackground{0.090f, 0.094f, 0.102f, 1.0f};
    Color axisText{0.698f, 0.714f, 0.749f, 1.0f};
    Color axisBorder{0.220f, 0.224f, 0.235f, 1.0f};
    Color crosshair{0.584f, 0.596f, 0.631f, 0.9f};
    Color bullish{0.149f, 0.651f, 0.604f, 1.0f};
    Color bearish{0.937f, 0.325f, 0.314f, 1.0f};
    Color hudText{0.820f, 0.831f, 0.863f, 1.0f};
    Color hudBackground{0.090f, 0.094f, 0.102f, 0.90f};

    float bodyWidthRatio = 0.72f;
    float wickWidthPixels = 1.0f;
    float minBodyHeightPixels = 1.0f;
    float gridLineWidthPixels = 1.0f;
    float priceAxisWidth = 78.0f;
    float timeAxisHeight = 26.0f;
    float minPriceLabelSpacing = 58.0f;
    float minTimeLabelSpacing = 96.0f;
    bool footprintEnabled = false;
    bool clusterEnabled = false;
    bool tpoEnabled = false;
    bool footprintShowPoc = true;
    Color footprintPocColor{1.0f, 0.72f, 0.18f, 1.0f};
    std::uint32_t footprintMaxLevels = 10;
    std::uint32_t footprintMinLevelTicks = 1;
    std::uint32_t footprintMaxLevelTicks = 1;
};

struct UiConfig {
    std::string fontPath = "fonts/Karla-Regular.ttf";
    float fontSize = 16.0f;
    bool showStats = true;
    bool showOhlcLegend = true;
    bool showCrosshair = true;
    int timezoneOffsetMinutes = 330; // Asia/Kolkata (IST)
};

struct DemoConfig {
    bool enabled = true;
    std::size_t historyCandles = 20'000;
    double ticksPerSecond = 25.0;
    double startPrice = 250.0;
    double volatility = 0.0009;
    std::uint64_t seed = 0xC0FFEEULL;
};

struct InteractionConfig {
    double wheelZoomSensitivity = 0.22;
};

struct AppConfig {
    WindowConfig window;
    RenderConfig render;
    ChartConfig chart;
    ChartStyle style;
    UiConfig ui;
    DemoConfig demo;
    InteractionConfig interaction;
};

// Reads a simple INI-style configuration file. Missing keys keep their
// defaults, so an absent or partial file is valid.
AppConfig loadConfig(const std::filesystem::path& path);

// Serialises the current config back to an INI file. Creates parent dirs.
void saveConfig(const std::filesystem::path& path, const AppConfig& config);

// Helpers for colour <-> hex string conversion.
std::string colorToHex(const Color& color);  // "#RRGGBBAA"

} // namespace vc
