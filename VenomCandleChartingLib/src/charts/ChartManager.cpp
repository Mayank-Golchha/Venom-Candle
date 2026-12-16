#include "charts/ChartManager.h"

#include <utility>

namespace vc {

Chart& ChartManager::createChart(std::string id, ChartConfig config)
{
    const auto existing = m_indices.find(id);
    if (existing != m_indices.end()) {
        return *m_charts[existing->second];
    }

    auto chart = std::make_unique<Chart>(std::move(config), m_marketCache);
    Chart& reference = *chart;
    for (const auto& existingChart : m_charts) {
        reference.shareOptionDataWith(*existingChart);
        const auto& existingConfig = existingChart->config();
        if (existingConfig.symbol == reference.config().symbol) {
            reference.shareMarketDepthWith(*existingChart);
            if (existingConfig.timeframe == reference.config().timeframe) {
                reference.shareMarketDataWith(*existingChart);
                break;
            }
        }
    }
    m_indices.emplace(std::move(id), m_charts.size());
    m_charts.push_back(std::move(chart));
    return reference;
}

bool ChartManager::removeChart(std::string_view id)
{
    const auto found = m_indices.find(std::string(id));
    if (found == m_indices.end()) return false;
    const std::size_t index = found->second;
    m_charts.erase(m_charts.begin() + static_cast<std::ptrdiff_t>(index));
    m_indices.erase(found);
    for (auto& [chartId, chartIndex] : m_indices) {
        (void)chartId;
        if (chartIndex > index) --chartIndex;
    }
    return true;
}

Chart& ChartManager::createIsolatedChart(std::string id, ChartConfig config)
{
    const auto existing = m_indices.find(id);
    if (existing != m_indices.end()) return *m_charts[existing->second];
    auto chart = std::make_unique<Chart>(std::move(config));
    Chart& reference = *chart;
    m_indices.emplace(std::move(id), m_charts.size());
    m_charts.push_back(std::move(chart));
    return reference;
}

Chart* ChartManager::find(std::string_view id)
{
    const auto it = m_indices.find(std::string(id));
    return it == m_indices.end() ? nullptr : m_charts[it->second].get();
}

const Chart* ChartManager::find(std::string_view id) const
{
    const auto it = m_indices.find(std::string(id));
    return it == m_indices.end() ? nullptr : m_charts[it->second].get();
}

void ChartManager::processPendingData()
{
    for (auto& chart : m_charts) {
        chart->processPendingData();
    }
}

} // namespace vc
