#pragma once

#include "indicators/api/PaneIndicator.h"

namespace vc {

// Relative Strength Index (Wilder smoothing).
class RSI : public PaneIndicator {
public:
    explicit RSI(int period = 14,
                 Color lineColor      = {0.9f, 0.6f, 0.1f, 1.0f},
                 Color obColor        = {0.9f, 0.3f, 0.3f, 0.7f},
                 Color osColor        = {0.3f, 0.8f, 0.4f, 0.7f});

    [[nodiscard]] std::string_view name() const noexcept override { return "RSI"; }

    void computeValueRange(double& outMin, double& outMax) const override;

protected:
    void computeAll(const CandleSeries& series) override;
    bool computeIncremental(const CandleSeries& series, std::size_t from) override;

private:
    int    m_period;
    double m_obLevel = 70.0;
    double m_osLevel = 30.0;
    Color  m_lineColor;
    Color  m_obColor;
    Color  m_osColor;
};

} // namespace vc
