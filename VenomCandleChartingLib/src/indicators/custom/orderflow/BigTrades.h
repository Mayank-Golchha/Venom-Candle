#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "indicators/api/OverlayIndicator.h"

namespace vc {

enum class BigTradeSide : std::uint8_t { Buy, Sell };
enum class BigTradeIntensity : std::uint8_t { Low, Medium, Strong };

struct BigTradeEvent {
    std::size_t candleIndex = 0;
    TimestampNs timestamp = 0;
    double price = 0.0;
    double size = 0.0;
    double strength = 0.0;
    float radius = 5.0f;
    BigTradeSide side = BigTradeSide::Buy;
    BigTradeIntensity intensity = BigTradeIntensity::Low;
    std::string label;
};

class BigTradesView {
public:
    virtual ~BigTradesView() = default;
    [[nodiscard]] virtual const std::vector<BigTradeEvent>& bigTradeEvents() const noexcept = 0;
    [[nodiscard]] virtual Color bigTradeBuyColor() const noexcept = 0;
    [[nodiscard]] virtual Color bigTradeSellColor() const noexcept = 0;
    [[nodiscard]] virtual bool bigTradeDiamondShape() const noexcept = 0;
    [[nodiscard]] virtual bool bigTradeShowLabels() const noexcept = 0;
};

// Aggregated footprint rows preserve aggressor side at each candle/price.
// This avoids copying and sorting the original historical ticks.
class BigTrades final : public OverlayIndicator, public BigTradesView {
public:
    explicit BigTrades(std::filesystem::path stateDirectory = {});
    ~BigTrades() override;

    [[nodiscard]] std::string_view name() const noexcept override { return "Big Trades"; }
    [[nodiscard]] bool usesFootprints() const noexcept override { return true; }
    void setActiveSymbol(std::string_view symbol) override;
    void updateVisibleRange(const CandleSeries& series, const FootprintView& footprints,
                            std::size_t first, std::size_t last) override;
    void commitVisibleRange() override;
    void invalidate() noexcept override;

    [[nodiscard]] const std::vector<BigTradeEvent>& bigTradeEvents() const noexcept override
    { return m_events; }
    [[nodiscard]] Color bigTradeBuyColor() const noexcept override { return m_buyColor; }
    [[nodiscard]] Color bigTradeSellColor() const noexcept override { return m_sellColor; }
    [[nodiscard]] bool bigTradeDiamondShape() const noexcept override { return m_diamond; }
    [[nodiscard]] bool bigTradeShowLabels() const noexcept override { return m_showLabels; }

protected:
    void onSettingsChanged() override;

private:
    void loadState();
    void saveState() const;
    [[nodiscard]] std::filesystem::path statePath() const;

    std::filesystem::path m_stateDirectory;
    std::string m_activeSymbol;
    int m_minIntensity = 0;
    int m_sampleCount = 2000;
    int m_recalibrationCandles = 10;
    double m_manualThreshold = 100.0;
    double m_minimumSize = 0.0;
    double m_maximumSize = 0.0; // zero disables the upper bound
    float m_percentile = 95.0f;
    float m_minRadius = 10.0f;
    float m_maxRadius = 30.0f;
    float m_mediumRatio = 1.75f;
    float m_strongRatio = 3.0f;
    bool m_automaticThreshold = true;
    bool m_useNotional = false;
    bool m_volatilityAdjust = false;
    bool m_recalibrateEachCandle = true;
    bool m_showBuys = true;
    bool m_showSells = true;
    bool m_diamond = false;
    bool m_showLabels = true;
    Color m_buyColor{0.16f, 0.78f, 0.37f, 0.90f};
    Color m_sellColor{0.91f, 0.20f, 0.22f, 0.90f};

    std::vector<BigTradeEvent> m_events;
    std::vector<BigTradeEvent> m_pendingEvents;
    bool m_hasPending = false;
    bool m_forceRebuild = true;
    std::uint64_t m_cachedSeriesRevision = 0;
    std::uint64_t m_cachedFootprintRevision = 0;
    std::size_t m_cachedFirst = 0;
    std::size_t m_cachedLast = 0;
    std::size_t m_cachedSeriesSize = 0;
    TimestampNs m_cachedFirstTime = 0;
    TimestampNs m_cachedLastTime = 0;
    int m_cachedSampleCount = 0;
    float m_cachedPercentile = 0.0f;
    double m_cachedManualThreshold = 0.0;
    bool m_cachedAuto = false;
    bool m_cachedNotional = false;
    bool m_cachedVolatilityAdjust = false;
};

} // namespace vc
