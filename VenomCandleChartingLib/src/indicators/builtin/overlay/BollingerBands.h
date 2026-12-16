#pragma once

#include "indicators/api/OverlayIndicator.h"

namespace vc {

class BollingerBands : public OverlayIndicator {
public:
    explicit BollingerBands(int period = 20, double multiplier = 2.0,
                            Color midColor  = {0.8f, 0.8f, 0.8f, 0.9f},
                            Color bandColor = {0.4f, 0.6f, 0.9f, 0.75f},
                            Color fillColor = {0.4f, 0.6f, 0.9f, 0.08f});

    [[nodiscard]] std::string_view name() const noexcept override { return "BollingerBands"; }
    [[nodiscard]] std::string legendLabel(const CandleSeries& series) const override;
    [[nodiscard]] Color legendColor() const override { return m_bandColor; }

protected:
    void computeAll(const CandleSeries& series) override;
    bool computeIncremental(const CandleSeries& series, std::size_t from) override;

private:
    int    m_period;
    double m_mult;
    Color  m_midColor;
    Color  m_bandColor;
    Color  m_fillColor;
};

} // namespace vc
