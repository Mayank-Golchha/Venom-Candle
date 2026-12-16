#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "utils/Rect.h"

namespace vc {
class Chart;

class OptionsFlowWindow {
public:
    explicit OptionsFlowWindow(std::uint64_t instanceId = 0) : m_instanceId(instanceId) {}
    void draw(Chart& chart, bool& open, const Rect* embeddedBounds = nullptr,
              int timezoneOffsetMinutes = 330, std::string_view embeddedId = {});
private:
    std::uint64_t m_instanceId = 0;
    std::vector<std::string> m_selectedSymbols;
    bool m_symbolsInitialized = false;
    int m_bucketMinutes = 1;
};
}
