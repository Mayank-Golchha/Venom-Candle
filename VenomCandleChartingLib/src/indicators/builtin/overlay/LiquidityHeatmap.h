#pragma once

#include <cstdint>
#include <chrono>
#include <map>
#include <string>
#include <vector>

#include "indicators/api/OverlayIndicator.h"

namespace vc {

struct LiquidityHeatmapCell {
    TimestampNs startTime = 0;
    TimestampNs endTime = 0;
    double lowPrice = 0.0;
    double highPrice = 0.0;
    double bidAverage = 0.0;
    double askAverage = 0.0;
    float bidShare = 0.5f;
    float intensity = 0.0f;
};

struct LiquidityHeatmapColumn {
    TimestampNs time = 0;
    std::vector<LiquidityHeatmapCell> cells;
};

struct LiquidityHeatmapLevel {
    double lowPrice = 0.0;
    double highPrice = 0.0;
    double bidAverage = 0.0;
    double askAverage = 0.0;
};

class LiquidityHeatmapView {
public:
    virtual ~LiquidityHeatmapView() = default;
    [[nodiscard]] virtual const std::vector<LiquidityHeatmapColumn>& heatmapColumns() const noexcept = 0;
    [[nodiscard]] virtual const std::vector<LiquidityHeatmapLevel>& heatmapProfile() const noexcept = 0;
    [[nodiscard]] virtual double heatmapMaxCell() const noexcept = 0;
    [[nodiscard]] virtual float heatmapResolution() const noexcept = 0;
    [[nodiscard]] virtual int heatmapProfileWidth() const noexcept = 0;
    [[nodiscard]] virtual Color heatmapBidColor() const noexcept = 0;
    [[nodiscard]] virtual Color heatmapAskColor() const noexcept = 0;
    [[nodiscard]] virtual Color heatmapPocColor() const noexcept = 0;
    [[nodiscard]] virtual bool heatmapShowCells() const noexcept = 0;
    [[nodiscard]] virtual bool heatmapShowProfile() const noexcept = 0;
    [[nodiscard]] virtual bool heatmapShowPoc() const noexcept = 0;
    [[nodiscard]] virtual bool heatmapShowWalls() const noexcept = 0;
    [[nodiscard]] virtual bool heatmapShowPressure() const noexcept = 0;
    [[nodiscard]] virtual float heatmapWallSigma() const noexcept = 0;
    [[nodiscard]] virtual float heatmapOpacity() const noexcept = 0;
    [[nodiscard]] virtual float heatmapIntensity() const noexcept = 0;
    [[nodiscard]] virtual double heatmapMinLiquidity() const noexcept = 0;
    [[nodiscard]] virtual TimestampNs heatmapStalenessNs() const noexcept = 0;
    [[nodiscard]] virtual bool heatmapShowBidAskSeparately() const noexcept = 0;
    [[nodiscard]] virtual bool heatmapShowPriceTrace() const noexcept = 0;
    [[nodiscard]] virtual Color heatmapPriceTraceColor() const noexcept = 0;
    [[nodiscard]] virtual double heatmapPocPrice() const noexcept = 0;
    [[nodiscard]] virtual double heatmapBidPressure() const noexcept = 0;
    [[nodiscard]] virtual bool heatmapHasPressure() const noexcept = 0;
};

class LiquidityHeatmap final : public OverlayIndicator, public LiquidityHeatmapView {
public:
    LiquidityHeatmap();
    [[nodiscard]] std::string_view name() const noexcept override { return "Liquidity Heatmap"; }
    [[nodiscard]] bool usesMarketDepth() const noexcept override { return true; }
    void setActiveSymbol(std::string_view symbol) override;
    void updateVisibleRange(const CandleSeries& series, const FootprintView& footprints,
                            const MarketDepthView& depth, std::size_t first,
                            std::size_t last) override;
    void commitVisibleRange() override;
    void invalidate() noexcept override;

    [[nodiscard]] const std::vector<LiquidityHeatmapColumn>& heatmapColumns() const noexcept override { return m_columns; }
    [[nodiscard]] const std::vector<LiquidityHeatmapLevel>& heatmapProfile() const noexcept override { return m_profile; }
    [[nodiscard]] double heatmapMaxCell() const noexcept override { return m_maxCell; }
    [[nodiscard]] float heatmapResolution() const noexcept override { return m_resolution; }
    [[nodiscard]] int heatmapProfileWidth() const noexcept override { return m_profileWidth; }
    [[nodiscard]] Color heatmapBidColor() const noexcept override { return m_bidColor; }
    [[nodiscard]] Color heatmapAskColor() const noexcept override { return m_askColor; }
    [[nodiscard]] Color heatmapPocColor() const noexcept override { return m_pocColor; }
    [[nodiscard]] bool heatmapShowCells() const noexcept override { return m_showCells; }
    [[nodiscard]] bool heatmapShowProfile() const noexcept override { return m_showProfile; }
    [[nodiscard]] bool heatmapShowPoc() const noexcept override { return m_showPoc; }
    [[nodiscard]] bool heatmapShowWalls() const noexcept override { return m_showWalls; }
    [[nodiscard]] bool heatmapShowPressure() const noexcept override { return m_showPressure; }
    [[nodiscard]] float heatmapWallSigma() const noexcept override { return m_wallSigma; }
    [[nodiscard]] float heatmapOpacity() const noexcept override { return m_opacity; }
    [[nodiscard]] float heatmapIntensity() const noexcept override { return m_intensity; }
    [[nodiscard]] double heatmapMinLiquidity() const noexcept override { return m_minLiquidity; }
    [[nodiscard]] TimestampNs heatmapStalenessNs() const noexcept override
    { return static_cast<TimestampNs>(m_stalenessSeconds) * 1'000'000'000LL; }
    [[nodiscard]] bool heatmapShowBidAskSeparately() const noexcept override { return m_showBidAskSeparately; }
    [[nodiscard]] bool heatmapShowPriceTrace() const noexcept override { return m_showPriceTrace; }
    [[nodiscard]] Color heatmapPriceTraceColor() const noexcept override { return m_priceTraceColor; }
    [[nodiscard]] double heatmapPocPrice() const noexcept override { return m_pocPrice; }
    [[nodiscard]] double heatmapBidPressure() const noexcept override { return m_bidPressure; }
    [[nodiscard]] bool heatmapHasPressure() const noexcept override { return m_hasPressure; }
    [[nodiscard]] Color legendColor() const override { return m_bidColor; }

protected:
    void onSettingsChanged() override;

private:
    [[nodiscard]] bool profileFeaturesEnabled() const noexcept
    { return m_showProfile || m_showPoc || m_showWalls; }

    struct WeightedCell { double bidSeconds = 0.0; double askSeconds = 0.0; };
    struct HistoryColumn {
        TimestampNs time = 0;
        double seconds = 0.0;
        std::map<std::int64_t, WeightedCell> cells;
    };
    struct SnapshotBin { std::int64_t bin = 0; double price = 0.0; double bid = 0.0; double ask = 0.0; };
    struct PendingState {
        std::vector<LiquidityHeatmapColumn> columns;
        std::vector<LiquidityHeatmapLevel> profile;
        double maxCell = 0.0;
        double pocPrice = 0.0;
        double bidPressure = 0.0;
        bool hasPressure = false;
    };

    // A one point default gives resting depth a readable height on common
    // index and equity charts; users can refine it for lower-priced symbols.
    float m_resolution = 1.0f;
    int m_profileWidth = 72;
    Color m_bidColor{0.12f, 0.92f, 0.38f, 0.9f};
    Color m_askColor{0.72f, 0.20f, 1.0f, 0.9f};
    Color m_pocColor{0.98f, 0.76f, 0.22f, 0.95f};
    bool m_showCells = true;
    bool m_showProfile = false;
    bool m_showPoc = false;
    bool m_showWalls = false;
    bool m_showPressure = false;
    float m_wallSigma = 1.5f;
    float m_opacity = 0.58f;
    float m_intensity = 1.0f;
    double m_minLiquidity = 0.0;
    int m_stalenessSeconds = 2;
    int m_historicalPersistence = 4000;
    int m_maxVisibleDepth = 128;
    int m_timeResolutionMs = 100;
    bool m_showBidAskSeparately = true;
    bool m_showPriceTrace = false;
    Color m_priceTraceColor{0.88f, 0.91f, 0.96f, 0.88f};
    std::string m_activeSymbol;
    std::map<TimestampNs, HistoryColumn> m_history;
    std::map<std::int64_t, WeightedCell> m_profileWeights;
    std::vector<SnapshotBin> m_snapshotBins;
    double m_totalSeconds = 0.0;
    double m_historyResolution = 1.0;
    std::chrono::steady_clock::time_point m_lastSample{};
    std::size_t m_lastBuiltFirst = ~std::size_t{0};
    std::size_t m_lastBuiltLast = ~std::size_t{0};
    TimestampNs m_lastBuiltFirstTime = 0;
    TimestampNs m_lastBuiltLastTime = 0;
    TimestampNs m_lastBuiltCurrentTime = 0;
    std::uint64_t m_lastBuiltDepthRevision = ~std::uint64_t{0};
    std::uint64_t m_cachedDepthRevision = ~std::uint64_t{0};
    std::vector<MarketDepthChange> m_historyEvents;
    PendingState m_pending;
    std::vector<LiquidityHeatmapColumn> m_columns;
    std::vector<LiquidityHeatmapLevel> m_profile;
    double m_maxCell = 0.0;
    double m_pocPrice = 0.0;
    double m_bidPressure = 0.0;
    bool m_hasPressure = false;
    bool m_hasPending = false;
    bool m_profileTracking = false;
    bool m_rebuildProfile = false;
};

} // namespace vc
