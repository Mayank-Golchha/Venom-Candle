#pragma once

#include <cstdint>
#include <map>
#include <vector>

#include "indicators/api/OverlayIndicator.h"

namespace vc {

struct DeltaProfileLevel {
    double lowPrice = 0.0;
    double highPrice = 0.0;
    double delta = 0.0;
};

// Optional rendering interface implemented by overlays that display a
// histogram for the current visible price range.
class VisibleRangeProfile {
public:
    virtual ~VisibleRangeProfile() = default;
    [[nodiscard]] virtual const std::vector<DeltaProfileLevel>& profileLevels() const noexcept = 0;
    [[nodiscard]] virtual int profileWidthPixels() const noexcept = 0;
    [[nodiscard]] virtual bool profileSnapLeft() const noexcept = 0;
    [[nodiscard]] virtual Color profilePositiveColor() const noexcept = 0;
    [[nodiscard]] virtual Color profileNegativeColor() const noexcept = 0;
};

class DeltaProfile final : public OverlayIndicator, public VisibleRangeProfile {
public:
    DeltaProfile();

    [[nodiscard]] std::string_view name() const noexcept override { return "Delta Profile"; }
    [[nodiscard]] bool usesFootprints() const noexcept override { return true; }

    void updateVisibleRange(const CandleSeries& series, const FootprintView& footprints,
                            std::size_t first, std::size_t last) override;
    void commitVisibleRange() override;
    void invalidate() noexcept override;

    [[nodiscard]] const std::vector<DeltaProfileLevel>& profileLevels() const noexcept override
    { return m_levels; }
    [[nodiscard]] int profileWidthPixels() const noexcept override { return m_widthPixels; }
    [[nodiscard]] bool profileSnapLeft() const noexcept override { return m_snapLeft; }
    [[nodiscard]] Color profilePositiveColor() const noexcept override { return m_positiveColor; }
    [[nodiscard]] Color profileNegativeColor() const noexcept override { return m_negativeColor; }

private:
    struct BinValue { std::int64_t index; double delta; };
    void rebuild(const CandleSeries& series, const FootprintView& footprints,
                 std::size_t first, std::size_t last, double resolution);

    int m_widthPixels = 160;
    float m_resolution = 0.01f;
    bool m_snapLeft = false;
    Color m_positiveColor{0.20f, 0.76f, 0.38f, 0.82f};
    Color m_negativeColor{0.91f, 0.20f, 0.22f, 0.82f};

    std::vector<DeltaProfileLevel> m_levels;
    std::vector<DeltaProfileLevel> m_pendingLevels;
    std::map<std::int64_t, double> m_binsCache;
    std::map<std::int64_t, double> m_lastContribution;
    bool m_hasPendingLevels = false;
    bool m_forceRebuild = true;
    std::uint64_t m_cachedSeriesRevision = 0;
    std::uint64_t m_cachedFootprintRevision = 0;
    std::size_t m_cachedFirst = 0;
    std::size_t m_cachedLast = 0;
    std::size_t m_cachedSeriesSize = 0;
    TimestampNs m_cachedFirstTime = 0;
    TimestampNs m_cachedLastTime = 0;
    double m_cachedResolution = 0.0;
    double m_effectiveResolution = 0.0;
};

} // namespace vc
