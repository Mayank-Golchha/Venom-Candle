#pragma once

#include <cstddef>
#include <vector>

#include "indicators/api/OverlayIndicator.h"

namespace vc {

struct StackedImbalanceRect {
    std::size_t candleIndex = 0;
    double lowPrice = 0.0;
    double highPrice = 0.0;
    Color color{};
};

class StackedImbalance final : public OverlayIndicator {
public:
    StackedImbalance();
    [[nodiscard]] std::string_view name() const noexcept override { return "Stacked Imbalance"; }
    [[nodiscard]] bool usesFootprints() const noexcept override { return true; }
    void updateVisibleRange(const CandleSeries&, const FootprintView&, std::size_t first,
                            std::size_t last) override;
    void commitVisibleRange() override;
    [[nodiscard]] const std::vector<StackedImbalanceRect>& rectangles() const noexcept { return m_rectangles; }
    [[nodiscard]] int rectangleWidthPixels() const noexcept { return m_widthPixels; }

private:
    int m_minimumImbalance = 3;
    int m_stackLevels = 3;
    int m_widthPixels = 200;
    float m_ratio = 3.0f;
    Color m_buyColor{0.20f, 0.82f, 0.42f, 0.30f};
    Color m_sellColor{0.92f, 0.24f, 0.28f, 0.30f};
    std::vector<StackedImbalanceRect> m_rectangles;
    std::vector<StackedImbalanceRect> m_pendingRectangles;
    bool m_hasPending = false;
};

} // namespace vc
