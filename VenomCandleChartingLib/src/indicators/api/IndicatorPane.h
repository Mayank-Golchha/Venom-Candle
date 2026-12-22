#pragma once

#include <cstddef>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include "indicators/api/PaneIndicator.h"

namespace vc {

class CandleSeries;
class IndicatorEngine;

// Container for one labelled pane that holds one or more PaneIndicators.
class IndicatorPane {
public:
    explicit IndicatorPane(std::string_view name);

    // Add an indicator to this pane and return a reference to it.
    template <typename T, typename... Args>
    T& addIndicator(Args&&... args)
    {
        static_assert(std::is_base_of_v<PaneIndicator, T>,
                      "T must derive from PaneIndicator");
        auto& ptr = m_indicators.emplace_back(
            std::make_unique<T>(std::forward<Args>(args)...));
        return static_cast<T&>(*ptr);
    }

    // Post update tasks for every indicator in this pane to the engine.
    void scheduleUpdates(IndicatorEngine& engine, const CandleSeries& series,
                         const FootprintView& footprints = FootprintView{},
                         const OptionGreeksView& greeks = OptionGreeksView{},
                         const TickView& ticks = TickView{});

    // Swap pending → committed for every indicator. Call after engine.flush().
    void commitPending();

    [[nodiscard]] std::string_view name() const noexcept { return m_name; }
    [[nodiscard]] std::span<const std::unique_ptr<PaneIndicator>> indicators() const noexcept
    {
        return m_indicators;
    }

    // Remove one indicator. The pane itself is left in place (possibly empty).
    void removeIndicator(std::size_t index);
    std::unique_ptr<PaneIndicator> takeIndicator(std::size_t index) {
        if (index >= m_indicators.size()) return {};
        auto result = std::move(m_indicators[index]);
        m_indicators.erase(m_indicators.begin() + static_cast<std::ptrdiff_t>(index));
        return result;
    }
    void appendIndicator(std::unique_ptr<PaneIndicator> indicator) { m_indicators.push_back(std::move(indicator)); }

    [[nodiscard]] bool empty() const noexcept { return m_indicators.empty(); }

    float heightPixels = 150.0f;
    bool  visible      = true;

private:
    std::string                              m_name;
    std::vector<std::unique_ptr<PaneIndicator>> m_indicators;
};

} // namespace vc
