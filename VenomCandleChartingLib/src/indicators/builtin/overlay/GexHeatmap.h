#pragma once

#include <chrono>
#include <filesystem>
#include <vector>

#include "indicators/api/OverlayIndicator.h"

namespace vc {

struct GexHeatmapLevel { double price = 0.0; double value = 0.0; };

class GexHeatmapView {
public:
    virtual ~GexHeatmapView() = default;
    [[nodiscard]] virtual const std::vector<GexHeatmapLevel>& gexLevels() const noexcept = 0;
    [[nodiscard]] virtual Color positiveColor() const noexcept = 0;
    [[nodiscard]] virtual Color negativeColor() const noexcept = 0;
    [[nodiscard]] virtual float bandOpacity() const noexcept = 0;
    [[nodiscard]] virtual float bandIntensity() const noexcept = 0;
    [[nodiscard]] virtual float bandThickness() const noexcept = 0;
    [[nodiscard]] virtual float horizontalExtension() const noexcept = 0;
};

class GexHeatmap final : public OverlayIndicator, public GexHeatmapView {
public:
    explicit GexHeatmap(std::filesystem::path settingsPath = {});
    [[nodiscard]] std::string_view name() const noexcept override { return "GEX Heatmap"; }
    [[nodiscard]] bool usesOptionChain() const noexcept override { return true; }
    void setActiveSymbol(std::string_view symbol) override;
    void updateOptionChain(const CandleSeries& series, const OptionChain& chain,
                           std::string_view underlying, TimestampNs now) override;
    void invalidate() noexcept override;
    [[nodiscard]] const std::vector<GexHeatmapLevel>& gexLevels() const noexcept override { return m_levels; }
    [[nodiscard]] Color positiveColor() const noexcept override { return m_positiveColor; }
    [[nodiscard]] Color negativeColor() const noexcept override { return m_negativeColor; }
    [[nodiscard]] float bandOpacity() const noexcept override { return m_opacity; }
    [[nodiscard]] float bandIntensity() const noexcept override { return m_intensity; }
    [[nodiscard]] float bandThickness() const noexcept override { return m_thickness; }
    [[nodiscard]] float horizontalExtension() const noexcept override { return m_extension; }
protected:
    void onSettingsChanged() override;
private:
    void loadSettings();
    void saveSettings() const;
    int m_topPositive = 8, m_topNegative = 8;
    Color m_positiveColor{0.08f, 0.82f, 0.72f, 1.0f};
    Color m_negativeColor{0.92f, 0.42f, 0.34f, 1.0f};
    float m_opacity = 0.28f, m_intensity = 1.0f, m_thickness = 12.0f, m_extension = 100.0f;
    double m_minimumGex = 0.0;
    int m_expiryFilter = 0; // 0 all, 1 nearest, n selects sorted expiry n-1
    int m_refreshSeconds = 60;
    bool m_autoUpdate = true;
    std::filesystem::path m_settingsPath;
    std::vector<GexHeatmapLevel> m_levels;
    TimestampNs m_lastCalculation = 0;
    TimestampNs m_lastAttempt = 0;
    std::string m_lastUnderlying;
    bool m_invalidated = true;
};

} // namespace vc
