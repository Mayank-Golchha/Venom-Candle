#pragma once
#include "indicators/api/PaneIndicator.h"

namespace vc {
class CVD : public PaneIndicator {
public:
    CVD();
    [[nodiscard]] std::string_view name() const noexcept override { return "CVD"; }
    void computeValueRange(double& outMin, double& outMax) const override;
    void computeVisibleValueRange(std::size_t first, std::size_t last, double& outMin, double& outMax) const override;
    bool drawSettingsUi() override;
protected:
    void computeAll(const CandleSeries& series) override;
private:
    int m_display = 0; // 0 line, 1 candles (histogram bars)
    Color m_color{0.15f, 0.65f, 0.95f, 1.0f};
};
}
