#pragma once

#include "indicators/api/PaneIndicator.h"

namespace vc {

// MACD(fast, slow, signal): macd line, signal line, histogram.
class MACD : public PaneIndicator {
public:
    explicit MACD(int fast = 12, int slow = 26, int signal = 9,
                  Color macdColor      = {0.3f, 0.7f, 0.9f, 1.0f},
                  Color signalColor    = {0.9f, 0.5f, 0.2f, 1.0f},
                  Color histPosFill    = {0.2f, 0.75f, 0.35f, 0.8f},
                  Color histNegFill    = {0.9f, 0.3f, 0.3f, 0.8f});

    [[nodiscard]] std::string_view name() const noexcept override { return "MACD"; }

    void computeValueRange(double& outMin, double& outMax) const override;
    void computeVisibleValueRange(std::size_t firstIndex, std::size_t lastIndex,
                                  double& outMin, double& outMax) const override;

protected:
    void computeAll(const CandleSeries& series) override;
    bool computeIncremental(const CandleSeries& series, std::size_t from) override;
    void onSettingsChanged() override;

private:
    int   m_fast;
    int   m_slow;
    int   m_signal;
    Color m_macdColor;
    Color m_signalColor;
    Color m_histPos;
    Color m_histNeg;
};

} // namespace vc
