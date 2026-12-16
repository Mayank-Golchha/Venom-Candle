#pragma once

#include "indicators/api/PaneIndicator.h"

namespace vc {

// Volume histogram pane.
class VolumePane : public PaneIndicator {
public:
    explicit VolumePane(Color bullColor = {0.15f, 0.65f, 0.60f, 0.75f},
                        Color bearColor = {0.94f, 0.33f, 0.31f, 0.75f});

    [[nodiscard]] std::string_view name() const noexcept override { return "Volume"; }

    void computeValueRange(double& outMin, double& outMax) const override;
    void computeVisibleValueRange(std::size_t firstIndex, std::size_t lastIndex,
                                  double& outMin, double& outMax) const override;

protected:
    void computeAll(const CandleSeries& series) override;
    bool computeIncremental(const CandleSeries& series, std::size_t from) override;

private:
    Color m_bullColor;
    Color m_bearColor;
};

} // namespace vc
