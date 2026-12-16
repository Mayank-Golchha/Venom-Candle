#pragma once

#include "indicators/api/OverlayIndicator.h"

namespace vc {

class SMA : public OverlayIndicator {
public:
    explicit SMA(int period = 20, Color color = {0.9f, 0.7f, 0.1f, 1.0f});

    [[nodiscard]] std::string_view name() const noexcept override { return "SMA"; }
    [[nodiscard]] std::string legendLabel(const CandleSeries& series) const override;
    [[nodiscard]] Color legendColor() const override { return m_color; }

protected:
    void computeAll(const CandleSeries& series) override;
    bool computeIncremental(const CandleSeries& series, std::size_t from) override;

private:
    int   m_period;
    Color m_color;
};

} // namespace vc
