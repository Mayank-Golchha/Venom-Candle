#pragma once

#include "indicators/api/Indicator.h"

// Forward-declare ImGui types so callers don't need to include imgui.h here.
struct ImDrawList;

namespace vc {

struct Rect;
class  ChartViewport;

// Base for objects drawn at specific chart coordinates (trendlines, shapes,
// buy/sell signals, Fibonacci levels, …).
// draw() is called from the render thread with a ready ImDrawList.
class AnnotationIndicator : public Indicator {
public:
    [[nodiscard]] IndicatorKind kind() const noexcept final { return IndicatorKind::Annotation; }

    // Render the annotation. `plot` is the pixel-space plot rectangle.
    virtual void draw(ImDrawList* dl,
                      const ChartViewport& viewport,
                      const Rect& plot) const = 0;
};

} // namespace vc
