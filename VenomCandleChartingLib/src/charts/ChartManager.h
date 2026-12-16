#pragma once

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "charts/Chart.h"
#include "data/MarketDataCache.h"

namespace vc {

// Owns chart instances and their update order. Multi-chart layouts can be
// added without changing Chart or the renderers.
class ChartManager {
public:
    ChartManager() : m_marketCache(std::make_shared<MarketDataCache>()) {}
    Chart& createChart(std::string id, ChartConfig config);
    bool removeChart(std::string_view id);
    // Create a chart with private market-data storage. Used by replay contexts
    // that must not share cached/live series with a matching live chart.
    Chart& createIsolatedChart(std::string id, ChartConfig config);

    [[nodiscard]] Chart* find(std::string_view id);
    [[nodiscard]] const Chart* find(std::string_view id) const;

    void processPendingData();

    [[nodiscard]] std::size_t size() const noexcept { return m_charts.size(); }
    [[nodiscard]] const std::vector<std::unique_ptr<Chart>>& charts() const noexcept { return m_charts; }
    // All charts managed here share immutable per-symbol candle/tick history
    // snapshots from the same cache. Chart view and indicator state stays local.
    [[nodiscard]] MarketDataCache& marketCache() noexcept { return *m_marketCache; }

private:
    std::vector<std::unique_ptr<Chart>> m_charts;
    std::unordered_map<std::string, std::size_t> m_indices;
    std::shared_ptr<MarketDataCache> m_marketCache;
};

} // namespace vc
