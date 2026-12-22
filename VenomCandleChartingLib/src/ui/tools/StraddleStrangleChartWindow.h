#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "data/OptionChain.h"

namespace vc {
class Chart;
class InstrumentCatalog;
struct Rect;

class StraddleStrangleChartWindow {
public:
    explicit StraddleStrangleChartWindow(std::uint64_t instanceId = 0) : m_instanceId(instanceId) {}
    void draw(Chart& chart, const InstrumentCatalog& instruments, bool& open,
              const Rect* embeddedBounds = nullptr, std::string_view embeddedId = {});
private:
    std::uint64_t m_instanceId = 0;
    std::string m_underlyingKey, m_symbol;
    std::int64_t m_expiry = 0;
    double m_callStrike = 0.0, m_putStrike = 0.0;
    int m_priceField = 3;
    bool m_showCombined = false;
    bool m_showCall = true, m_showPut = true;
    int m_timeframe = 0;
    double m_zoom = 1.0, m_pan = 0.0;
    std::optional<OptionContractKey> m_requestedCall, m_requestedPut;
};
}
