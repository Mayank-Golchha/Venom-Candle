#include "indicators/builtin/overlay/StackedImbalance.h"

#include <algorithm>
#include <cmath>

#include "data/CandleSeries.h"

namespace vc {

StackedImbalance::StackedImbalance()
{
    addIntParam("Minimum side volume", &m_minimumImbalance, 0, 1000000);
    addIntParam("Stack levels", &m_stackLevels, 2, 20);
    addIntParam("Rectangle width (px)", &m_widthPixels, 8, 600);
    addFloatParam("Imbalance ratio", &m_ratio, 1.01f, 20.0f, "%.2f");
    addColorParam("Buy imbalance", &m_buyColor);
    addColorParam("Sell imbalance", &m_sellColor);
}

void StackedImbalance::updateVisibleRange(const CandleSeries& series, const FootprintView& footprints,
                                         std::size_t first, std::size_t last)
{
    m_pendingRectangles.clear();
    if (!series.empty() && first < series.size()) {
        last = std::min(last, series.size() - 1);
        const double ratio = std::max(1.01, static_cast<double>(m_ratio));
        const double minimum = static_cast<double>(std::max(0, m_minimumImbalance));
        for (std::size_t i = first; i <= last; ++i) {
            const FootprintLevels* levels = footprints.forCandle(series[i].openTime);
            if (!levels || levels->empty()) continue;
            std::vector<int> side(levels->size(), 0);
            for (std::size_t j = 0; j < levels->size(); ++j) {
                const auto& row = (*levels)[j];
                if (!std::isfinite(row.buy) || !std::isfinite(row.sell)) continue;
                // Add one to both sides so a zero-volume side can still be
                // compared without division by zero.
                const double buy = std::max(0.0, row.buy) + 1.0;
                const double sell = std::max(0.0, row.sell) + 1.0;
                if (row.buy >= minimum && buy >= sell * ratio) side[j] = 1;
                else if (row.sell >= minimum && sell >= buy * ratio) side[j] = -1;
            }
            for (std::size_t begin = 0; begin < side.size();) {
                if (side[begin] == 0) { ++begin; continue; }
                std::size_t end = begin + 1;
                while (end < side.size() && side[end] == side[begin]) ++end;
                if (end - begin >= static_cast<std::size_t>(std::max(2, m_stackLevels))) {
                    const auto& bottom = (*levels)[begin];
                    const auto& top = (*levels)[end - 1];
                    m_pendingRectangles.push_back({i, bottom.lowPrice(), top.highPrice(),
                        side[begin] > 0 ? m_buyColor : m_sellColor});
                }
                begin = end;
            }
        }
    }
    m_hasPending = true;
}

void StackedImbalance::commitVisibleRange()
{
    if (!m_hasPending) return;
    m_rectangles = std::move(m_pendingRectangles);
    m_pendingRectangles.clear();
    m_hasPending = false;
}

} // namespace vc
