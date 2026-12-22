#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "core/Config.h"  // vc::Color

namespace vc {

// ---- Settings parameters -------------------------------------------------
//
// Indicators can register their editable values with the generic settings
// system (see Indicator::addIntParam / addColorParam / …). Each parameter
// carries a `showInSettings` flag: only parameters with this flag set to true
// are exposed in the per-indicator settings popup. This lets an indicator keep
// internal knobs registered while hiding them from users.
enum class IndicatorParamType {
    Int,
    Float,
    Double,
    Bool,
    Color
};

struct IndicatorParam {
    // Optional labels for integer choices, indexed from zero.
    std::string        label;
    IndicatorParamType type = IndicatorParamType::Float;
    void*              value = nullptr;   // points at the owning indicator's member
    double             minValue = 0.0;
    double             maxValue = 0.0;
    const char*        format = "%.2f";
    bool               showInSettings = true;  // opt-in flag for the settings popup
    std::vector<std::string> choices;
};

// A single data point on the value axis.
struct IndicatorPoint {
    std::size_t index = 0;  // candle index in the base series
    double      value = 0.0;
};

// A polyline drawn on the chart (overlay or pane).
struct IndicatorLine {
    std::vector<IndicatorPoint> points;
    Color       color{0.9f, 0.7f, 0.2f, 1.0f};
    float       lineWidth = 1.5f;
    std::string label;
    // Draw horizontal segments followed by vertical transitions, as used by
    // cumulative and other bar-stepped series.
    bool stepped = false;
};

struct OverlayStatusBadge {
    std::string text;
    Color fillColor{0.20f, 0.22f, 0.26f, 0.96f};
    Color textColor{0.90f, 0.92f, 0.96f, 1.0f};
};

// A filled band between two parallel polylines.
struct IndicatorBand {
    std::vector<IndicatorPoint> upper;
    std::vector<IndicatorPoint> lower;
    Color fillColor{0.4f, 0.6f, 0.9f, 0.15f};
    Color upperColor{0.4f, 0.6f, 0.9f, 0.80f};
    Color lowerColor{0.4f, 0.6f, 0.9f, 0.80f};
    float lineWidth = 1.0f;
};

// A price anchored chart marker, used for entry and event arrows.
struct IndicatorMarker {
    std::size_t index = 0;
    double value = 0.0;
    Color color{0.2f, 0.8f, 0.4f, 1.0f};
    bool pointsUp = true;
};

// A single vertical bar (histogram element).
struct IndicatorBar {
    std::size_t index = 0;
    double      value = 0.0;
    Color       color{0.4f, 0.7f, 0.4f, 0.85f};
};

struct IndicatorCandle {
    std::size_t index = 0;
    double open = 0.0, high = 0.0, low = 0.0, close = 0.0;
    Color color{0.2f, 0.8f, 0.6f, 1.0f};
};

} // namespace vc
