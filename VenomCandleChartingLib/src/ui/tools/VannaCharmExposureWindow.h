#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "data/Tick.h"

namespace vc {
class Chart;
class InstrumentCatalog;
struct Rect;

class VannaCharmExposureWindow {
public:
    explicit VannaCharmExposureWindow(std::uint64_t instanceId = 0) : m_instanceId(instanceId) {}
    void draw(Chart& chart, const InstrumentCatalog& instruments, bool& open,
              const Rect* embeddedBounds = nullptr, std::string_view embeddedId = {});
private:
    struct Sample { TimestampNs timestamp = 0; double vanna = 0.0, charm = 0.0; };
    std::uint64_t m_instanceId = 0;
    std::string m_underlyingKey, m_symbol;
    TimestampNs m_expiry = 0, m_lastSampleTime = 0;
    int m_signConvention = 0, m_normalization = 0, m_days = 5;
    bool m_timeWeight = false, m_independentVannaScale = true, m_independentCharmScale = true;
    TimestampNs m_previousExpiry = -1;
    int m_previousSign = -1;
    std::vector<Sample> m_samples;
};
}
