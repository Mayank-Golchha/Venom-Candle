#pragma once

#include <optional>

#include "layout/LayoutManager.h"

namespace vc {

// Reusable visual layout preset picker. Selection is reported to stdout only.
class LayoutPresetPicker {
public:
    [[nodiscard]] std::optional<LayoutPreset> draw();
private:
    bool m_open = false;
};

} // namespace vc
