#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace vc {
class Chart;
class InstrumentCatalog;
struct Rect;

class OptionHeatmapWindow {
public:
    explicit OptionHeatmapWindow(std::uint64_t instanceId = 0) : m_instanceId(instanceId) {}
    void draw(Chart& chart, const InstrumentCatalog& instruments, bool& open,
              const Rect* embeddedBounds = nullptr, std::string_view embeddedId = {});
private:
    std::uint64_t m_instanceId = 0;
    std::string m_underlyingKey, m_symbol;
    int m_metric = 0, m_side = 0, m_signConvention = 0, m_strikeCount = 24, m_expiryCount = 3;
};
}
