#pragma once

#include <atomic>
#include <cstdint>
#include <cstddef>
#include <vector>

#include "indicators/api/PaneIndicator.h"

namespace vc {

struct SplitCVDPoint {
    TimestampNs timestamp = 0;
    double cum_buy_vol = 0.0;
    double cum_sell_vol = 0.0;
    std::size_t barIndex = 0;
};

struct SplitCVDState {
    double cum_buy_vol = 0.0;
    double cum_sell_vol = 0.0;
    std::vector<SplitCVDPoint> points;

    void reset() noexcept {
        cum_buy_vol = 0.0;
        cum_sell_vol = 0.0;
        points.clear();
    }
};

// Split cumulative aggressive buy/sell volume. Historical bars seed from
// footprints; live changes consume each classified tick batch exactly once.
class SplitCVD : public PaneIndicator {
public:
    SplitCVD();
    [[nodiscard]] std::string_view name() const noexcept override { return "Split CVD"; }
    [[nodiscard]] bool usesFootprints() const noexcept override { return false; }
    [[nodiscard]] bool usesTicks() const noexcept override { return true; }
    void computeValueRange(double& outMin, double& outMax) const override;
    void computeVisibleValueRange(std::size_t firstIndex, std::size_t lastIndex,
                                  double& outMin, double& outMax) const override;
    bool drawSettingsUi() override;

protected:
    void onTicks(const CandleSeries& series, std::span<const Tick> ticks) override;
    bool computeTickUpdate(const CandleSeries& series) override;
    void computeAll(const CandleSeries& series, const FootprintView& footprints) override;
    void onSettingsChanged() override { m_needsSeed = true; }

private:
    SplitCVDState m_state;
    Color m_buyColor{0.08f, 0.57f, 0.91f, 1.0f};
    Color m_sellColor{0.93f, 0.36f, 0.17f, 1.0f};
    bool m_resetEachSession = true;
    std::atomic<bool> m_resetRequested{false};
    bool m_seeded = false;
    bool m_needsSeed = false;
    TimestampNs m_firstBarTime = 0;
    std::size_t m_lastSeriesSize = 0;
    std::int64_t m_activeSession = 0;
};

} // namespace vc
