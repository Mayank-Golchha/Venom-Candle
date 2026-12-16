#pragma once

#include <vector>

#include "indicators/api/PaneIndicator.h"

namespace vc {

// Per-candle aggressive buy volume minus aggressive sell volume, read from the
// same historical and live footprint rows used by the footprint renderer.
class VolumeDelta : public PaneIndicator {
public:
    VolumeDelta();

    [[nodiscard]] std::string_view name() const noexcept override { return "Volume Delta"; }
    [[nodiscard]] bool usesFootprints() const noexcept override { return true; }
    void computeValueRange(double& outMin, double& outMax) const override;
    void computeVisibleValueRange(std::size_t firstIndex, std::size_t lastIndex,
                                  double& outMin, double& outMax) const override;

protected:
    void computeAll(const CandleSeries& series, const FootprintView& footprints) override;

private:
    Color m_positiveColor{0.12f, 0.72f, 0.52f, 0.85f};
    Color m_negativeColor{0.92f, 0.28f, 0.30f, 0.85f};
};

} // namespace vc
