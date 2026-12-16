#pragma once

#include "indicators/api/OverlayIndicator.h"

namespace vc {

// Rolling Ornstein-Uhlenbeck mean reversion overlay. It uses only the chart's
// current candle history; no broker login or external data download is needed.
class OURegime : public OverlayIndicator {
public:
    OURegime();
    [[nodiscard]] std::string_view name() const noexcept override { return "OU Regime"; }
    [[nodiscard]] std::string legendLabel(const CandleSeries& series) const override;
    [[nodiscard]] Color legendColor() const override { return {0.56f, 0.35f, 0.82f, 1.0f}; }

protected:
    void computeAll(const CandleSeries& series) override;
    bool computeIncremental(const CandleSeries& series, std::size_t from) override;
    void onSettingsChanged() override;

private:
    int m_anchorMode = 0; // 0 EMA, 1 session VWAP
    int m_emaLength = 150;
    int m_timeframeMultiplier = 1;
    int m_ouWindow = 300;
    int m_horizon = 12;
    int m_cooldown = 12;
    float m_probability = 0.65f;
    float m_zMin = 1.5f;
    float m_costBps = 8.0f;
};

} // namespace vc
