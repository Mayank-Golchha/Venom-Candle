#pragma once

#include "core/Config.h"

namespace vc {

// Generic reusable settings panel built on Dear ImGui.
//
// Extend it by adding new tab methods (drawXxxTab) and calling them from
// draw(). The caller is responsible for reacting to changes:
//
//   if (m_settings.draw(m_config)) {
//       m_chartRenderer.updateStyle(m_config.style);
//   }
//
class SettingsPanel {
public:
    // Show the floating window on the next draw() call.
    void open() noexcept;

    [[nodiscard]] bool isOpen() const noexcept { return m_open; }

    // Must be called inside an active ImGui frame.
    // Returns true if any configurable value changed this frame.
    // Sets requestSave to true when the user clicks "Save to File".
    bool draw(AppConfig& config, bool& requestSave);

private:
    bool drawColorsTab(ChartStyle& style);
    bool drawCandleTab(ChartStyle& style);

    bool m_open      = false;
    bool m_firstOpen = true;   // centres the window on first appearance
};

} // namespace vc
