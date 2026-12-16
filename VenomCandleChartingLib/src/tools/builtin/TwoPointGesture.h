#pragma once

#include <cmath>
#include <optional>

#include "tools/Tool.h"

namespace vc::tools {

// Shared click-click or press-drag-release interaction for two anchor tools.
class TwoPointGesture {
public:
    [[nodiscard]] bool active() const noexcept { return m_anchor.has_value(); }
    [[nodiscard]] const ToolPoint& anchor() const noexcept { return *m_anchor; }
    [[nodiscard]] const ToolPoint& preview() const noexcept { return m_preview; }
    void move(const ToolPointer& pointer) noexcept { if (m_anchor) m_preview = pointer.chart; }
    void reset() noexcept { m_anchor.reset(); m_firstPress = false; }

    bool press(const ToolPointer& pointer, ToolPoint& end) noexcept
    {
        if (!m_anchor) {
            m_anchor = pointer.chart; m_preview = pointer.chart;
            m_downScreen = pointer.screen; m_firstPress = true;
            return false;
        }
        end = pointer.chart;
        return true;
    }

    bool release(const ToolPointer& pointer, ToolPoint& end) noexcept
    {
        if (!m_anchor || !m_firstPress) return false;
        m_firstPress = false;
        if (std::hypot(pointer.screen.x - m_downScreen.x, pointer.screen.y - m_downScreen.y) < 4.0f) return false;
        end = pointer.chart;
        return true;
    }

private:
    std::optional<ToolPoint> m_anchor;
    ToolPoint m_preview{};
    ImVec2 m_downScreen{};
    bool m_firstPress = false;
};

} // namespace vc::tools
