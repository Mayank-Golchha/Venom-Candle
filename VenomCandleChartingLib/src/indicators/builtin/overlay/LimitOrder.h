#pragma once

#include <cstdint>
#include <vector>

#include "indicators/builtin/overlay/DeltaProfile.h"

namespace vc {

// Visible-range profile of resting bid depth (positive) versus ask depth
// (negative), using the same price-axis renderer as Delta Profile.
class LimitOrder final : public OverlayIndicator, public VisibleRangeProfile {
public:
    LimitOrder();

    [[nodiscard]] std::string_view name() const noexcept override { return "Limit Order"; }
    [[nodiscard]] bool usesMarketDepth() const noexcept override { return true; }

    void updateVisibleRange(const CandleSeries& series, const FootprintView& footprints,
                            const MarketDepthView& depth, std::size_t first,
                            std::size_t last) override;
    void commitVisibleRange() override;
    void invalidate() noexcept override;

    [[nodiscard]] const std::vector<DeltaProfileLevel>& profileLevels() const noexcept override
    { return m_levels; }
    [[nodiscard]] int profileWidthPixels() const noexcept override { return m_widthPixels; }
    [[nodiscard]] bool profileSnapLeft() const noexcept override { return m_snapLeft; }
    [[nodiscard]] Color profilePositiveColor() const noexcept override { return m_bidColor; }
    [[nodiscard]] Color profileNegativeColor() const noexcept override { return m_askColor; }

private:
    int m_widthPixels = 160;
    float m_resolution = 0.01f;
    bool m_snapLeft = false;
    Color m_bidColor{0.20f, 0.76f, 0.38f, 0.82f};
    Color m_askColor{0.91f, 0.20f, 0.22f, 0.82f};
    std::vector<DeltaProfileLevel> m_levels;
    std::vector<DeltaProfileLevel> m_pendingLevels;
    std::uint64_t m_cachedDepthRevision = ~std::uint64_t{0};
    std::uint64_t m_cachedSeriesRevision = ~std::uint64_t{0};
    std::size_t m_cachedFirst = ~std::size_t{0};
    std::size_t m_cachedLast = ~std::size_t{0};
    float m_cachedResolution = -1.0f;
    bool m_hasPendingLevels = false;
    bool m_forceRebuild = true;
};

} // namespace vc
