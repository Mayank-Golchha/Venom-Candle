#pragma once

#include <chrono>
#include <cstdint>
#include <string_view>
#include <vector>

#include "data/MarketDepth.h"
#include "utils/Rect.h"

namespace vc {
class Chart;

// Standalone market depth ladder. Snapshot reads are throttled independently
// from the application render loop, and only rows that fit are submitted to UI.
class DOMWindow {
public:
    explicit DOMWindow(std::uint64_t instanceId = 0) : m_instanceId(instanceId) {}
    void draw(const Chart& chart, bool& open, const Rect* embeddedBounds = nullptr,
              std::string_view embeddedId = {});
private:
    std::uint64_t m_instanceId = 0;
    std::uint64_t m_revision = 0;
    std::chrono::steady_clock::time_point m_lastSnapshot{};
    std::vector<MarketDepthLevel> m_levels;
};
} // namespace vc
