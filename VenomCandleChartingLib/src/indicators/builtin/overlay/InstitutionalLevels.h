#pragma once

#include <array>
#include <cmath>
#include <optional>
#include <string>
#include <vector>

#include "indicators/api/OverlayIndicator.h"
#include "data/TickClassifier.h"

namespace vc {

class InstitutionalLevels final : public OverlayIndicator {
public:
    InstitutionalLevels();
    [[nodiscard]] std::string_view name() const noexcept override { return "Institutional Levels"; }
    [[nodiscard]] bool usesTicks() const noexcept override { return true; }
    bool drawSettingsUi() override;
    void invalidate() noexcept override;
    void setInstrumentTickSize(double value) noexcept { if (value > 0.0 && std::isfinite(value)) m_tickSize = value; }
    void setActiveSymbol(std::string_view symbol) override;
    [[nodiscard]] bool isCurrentSessionSelected() const noexcept { return m_sessionChoice == 0; }

protected:
    void onTicks(const CandleSeries&, std::span<const Tick> ticks) override;
    bool computeTickUpdate(const CandleSeries& series) override;
    void computeAll(const CandleSeries& series, const FootprintView& footprints,
                    const OptionGreeksView& greeks, const MarketDepthView& depth) override;

private:
    enum Level : std::size_t {
        TopBuyImbalance, TopSellImbalance, AggressiveBuying, AggressiveSelling,
        BiggestBuyExecution, BiggestSellExecution, BuyAbsorption, SellAbsorption,
        MaximumPositiveDelta, MaximumNegativeDelta, SessionPoc, DeltaFlip,
        TemporalDeltaFlip, TrappedBuyers, TrappedSellers, LiquiditySweep, LevelCount
    };
    void calculate(const CandleSeries& series);
    std::vector<Tick> m_ticks;
    std::string m_activeSymbol;
    std::array<bool, LevelCount> m_show{};
    std::array<Color, LevelCount> m_colors{};
    int m_sessionChoice = 0; // current, previous, historical
    int m_sessionsBack = 2;
    int m_sessionTimezoneMinutes = 330;
    int m_sessionOpenMinute = 555;
    int m_sessionCloseMinute = 930;
    int m_minimumVolume = 1;
    int m_largeTradeThreshold = 25;
    int m_minimumStack = 3;
    int m_observationTrades = 20;
    int m_adverseTicks = 3;
    int m_minimumEvidence = 2;
    double m_tickSize = 0.01;
    float m_imbalanceRatio = 3.0f;
    TickClassifier m_classifier;
};

} // namespace vc
