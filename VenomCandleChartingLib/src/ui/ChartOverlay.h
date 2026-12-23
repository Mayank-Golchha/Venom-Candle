#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

#include "charts/Chart.h"
#include "charts/ChartEventTag.h"
#include "charts/ChartLayout.h"
#include "core/Config.h"

namespace vc {

struct RenderStats {
    double fps = 0.0;
    std::size_t totalCandles = 0;
    std::size_t visibleCandles = 0;
    std::size_t instances = 0;
    std::uint32_t lodLevel = 0;
};

// Actions requested by the overlay that the caller (Application) must act on.
struct OverlayAction {
    bool openSettings = false;  // user chose "Chart Settings…" from context menu
    bool resetView    = false;  // user chose "Reset View" from context menu
};

// ImGui overlay: axes, labels, crosshair, last-price line, OHLC legend,
// performance HUD, and right-click context menu.
class ChartOverlay {
public:
    [[nodiscard]] OverlayAction draw(const Chart& chart,
                                    const ChartLayout& layout,
                                    const AppConfig& config,
                                    const RenderStats& stats,
                                    std::span<const ChartEventTag> eventTags = {},
                                    bool interactive = true);

private:
    bool m_resultPopupOpen = false;
    std::string m_resultPopupTitle;
    std::string m_resultPopupDate;
    float m_resultPopupX = 0.0f;
    float m_resultPopupY = 0.0f;
};

} // namespace vc
