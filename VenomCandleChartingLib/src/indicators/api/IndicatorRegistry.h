#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "indicators/api/Indicator.h"

namespace vc {

class Chart;

struct IndicatorRegistration {
    std::string name;
    IndicatorKind kind = IndicatorKind::Overlay;
    std::function<void(Chart&)> addToChart;
};

// Chart-owned list of indicators that the host makes available in its UI.
// Factories can use any of Chart's public indicator APIs, including custom types.
class IndicatorRegistry {
public:
    bool registerIndicator(std::string name, IndicatorKind kind,
                           std::function<void(Chart&)> addToChart)
    {
        if (name.empty() || !addToChart) return false;
        for (auto& entry : m_entries) {
            if (entry.name == name) {
                entry.kind = kind;
                entry.addToChart = std::move(addToChart);
                return true;
            }
        }
        m_entries.push_back({std::move(name), kind, std::move(addToChart)});
        return true;
    }

    [[nodiscard]] const std::vector<IndicatorRegistration>& all() const noexcept { return m_entries; }
    [[nodiscard]] const IndicatorRegistration* find(std::string_view name) const noexcept
    {
        for (const auto& entry : m_entries) if (entry.name == name) return &entry;
        return nullptr;
    }

private:
    std::vector<IndicatorRegistration> m_entries;
};

} // namespace vc
