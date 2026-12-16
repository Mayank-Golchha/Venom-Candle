#pragma once

#include "indicators/api/OverlayIndicator.h"

namespace vc {

class EMA : public OverlayIndicator {
public:
    explicit EMA(int period = 20, Color color = {0.2f, 0.8f, 0.9f, 1.0f});

    [[nodiscard]] std::string_view name() const noexcept override { return "EMA"; }
    [[nodiscard]] std::string legendLabel(const CandleSeries& series) const override;
    [[nodiscard]] Color legendColor() const override { return m_color; }

protected:
    void computeAll(const CandleSeries& series) override;
    bool computeIncremental(const CandleSeries& series, std::size_t from) override;
    void onSettingsChanged() override;

private:
    int    m_period;
    Color  m_color;
    double m_k = 0.0;
    double m_lastEma   = 0.0;
    std::size_t m_lastIndex = 0;
};

} // namespace vc
