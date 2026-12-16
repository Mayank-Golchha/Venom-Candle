#pragma once

#include <vector>
#include <string_view>
#include <vulkan/vulkan.h>

#include "data/Tick.h"
#include "utils/Rect.h"

namespace vc {

class Chart;

// Independent floating ImGui window for the selected chart's bounded live tape.
class TimeAndSalesWindow {
public:
    explicit TimeAndSalesWindow(std::uint64_t instanceId = 0) : m_instanceId(instanceId) {}
    void draw(const Chart& chart, VkDescriptorSet logo, bool& open,
              const Rect* embeddedBounds = nullptr, int timezoneOffsetMinutes = 330,
              std::string_view embeddedId = {});

private:
    std::uint64_t m_instanceId = 0;
    bool m_minimized = false;
    bool m_maximized = false;
    bool m_hasNormalRect = false;
    bool m_restoreNormalRect = false;
    float m_normalX = 0.0f, m_normalY = 0.0f, m_normalW = 460.0f, m_normalH = 520.0f;
    std::vector<Tick> m_snapshot;
};

} // namespace vc
