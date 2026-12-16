#pragma once

#include "indicators/api/OverlayIndicator.h"

namespace vc {

class VWAP : public OverlayIndicator {
public:
    explicit VWAP(Color color = {0.9f, 0.5f, 0.9f, 1.0f});

    [[nodiscard]] std::string_view name() const noexcept override { return "VWAP"; }
    [[nodiscard]] std::string legendLabel(const CandleSeries& series) const override;
    [[nodiscard]] Color legendColor() const override { return m_color; }

protected:
    void computeAll(const CandleSeries& series) override;
    bool computeIncremental(const CandleSeries& series, std::size_t from) override;

private:
    void onSettingsChanged() override;

    Color       m_color;
    int         m_period = 0; // 0 = session VWAP; otherwise a rolling bar count.
    int         m_deviationBands = 2;
    double      m_cumulativePV  = 0.0;
    double      m_cumulativeVol = 0.0;
    std::size_t m_lastCommittedIndex = 0;
};

} // namespace vc
