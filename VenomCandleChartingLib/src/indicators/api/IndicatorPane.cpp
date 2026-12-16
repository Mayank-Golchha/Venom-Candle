#include "indicators/api/IndicatorPane.h"

#include "data/CandleSeries.h"
#include "indicators/api/IndicatorEngine.h"

namespace vc {

IndicatorPane::IndicatorPane(std::string_view name)
    : m_name(name)
{
}

void IndicatorPane::scheduleUpdates(IndicatorEngine& engine,
                                    const CandleSeries& series,
                                    const FootprintView& footprints,
                                    const OptionGreeksView& greeks,
                                    const TickView& ticks)
{
    for (auto& ind : m_indicators) {
        PaneIndicator* ptr = ind.get();
        engine.submit([ptr, &series, footprints, greeks, ticks] { ptr->update(series, footprints, greeks, ticks); });
    }
}

void IndicatorPane::commitPending()
{
    for (auto& ind : m_indicators) {
        ind->commitPending();
    }
}

void IndicatorPane::removeIndicator(std::size_t index)
{
    if (index < m_indicators.size()) {
        m_indicators.erase(m_indicators.begin() + static_cast<std::ptrdiff_t>(index));
    }
}

} // namespace vc
