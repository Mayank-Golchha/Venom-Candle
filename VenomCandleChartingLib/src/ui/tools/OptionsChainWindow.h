#pragma once

#include <string>
#include <vector>
#include <cstdint>
#include <string_view>

#include "data/OptionChain.h"
#include "utils/Rect.h"

namespace vc {

class Chart;
class InstrumentCatalog;

class OptionsChainWindow {
public:
    explicit OptionsChainWindow(std::uint64_t instanceId = 0) : m_instanceId(instanceId) {}
    void draw(Chart& chart, const InstrumentCatalog& instruments, bool& open,
              const Rect* embeddedBounds = nullptr, std::string_view embeddedId = {});

private:
    std::uint64_t m_instanceId = 0;
    std::string m_underlyingKey;
    std::string m_symbol;
    TimestampNs m_expiry = 0;
    std::vector<OptionContractQuote> m_rows;
    bool m_centerAtmOnNextDraw = true;
};

} // namespace vc
