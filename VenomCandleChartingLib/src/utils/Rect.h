#pragma once

namespace vc {

// Axis-aligned rectangle in pixel space. The origin is the top-left corner.
struct Rect {
    double x = 0.0;
    double y = 0.0;
    double w = 0.0;
    double h = 0.0;

    [[nodiscard]] double right() const noexcept { return x + w; }
    [[nodiscard]] double bottom() const noexcept { return y + h; }
    [[nodiscard]] bool empty() const noexcept { return w <= 0.0 || h <= 0.0; }

    [[nodiscard]] bool contains(double px, double py) const noexcept
    {
        return px >= x && px < right() && py >= y && py < bottom();
    }

    [[nodiscard]] bool operator==(const Rect&) const noexcept = default;
};

} // namespace vc
