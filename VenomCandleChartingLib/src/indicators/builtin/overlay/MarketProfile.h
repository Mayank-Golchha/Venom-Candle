#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "indicators/api/OverlayIndicator.h"

namespace vc {

struct MarketProfileRow {
    double lowPrice = 0.0;
    double highPrice = 0.0;
    std::vector<unsigned> periods;
    double volume = 0.0;
};

class MarketProfileView {
public:
    virtual ~MarketProfileView() = default;
    [[nodiscard]] virtual const std::vector<MarketProfileRow>& marketProfileRows() const noexcept = 0;
    [[nodiscard]] virtual Color marketProfileLowColor() const noexcept = 0;
    [[nodiscard]] virtual Color marketProfileHighColor() const noexcept = 0;
    [[nodiscard]] virtual Color marketProfilePocColor() const noexcept = 0;
    [[nodiscard]] virtual Color marketProfileValueAreaColor() const noexcept = 0;
    [[nodiscard]] virtual Color marketProfileMarkerColor() const noexcept = 0;
    [[nodiscard]] virtual int marketProfileWidth() const noexcept = 0;
    [[nodiscard]] virtual bool marketProfileSnapLeft() const noexcept = 0;
    [[nodiscard]] virtual bool marketProfileShowLetters() const noexcept = 0;
    [[nodiscard]] virtual bool marketProfileShowSinglePrints() const noexcept = 0;
    [[nodiscard]] virtual bool marketProfileShowPoc() const noexcept = 0;
    [[nodiscard]] virtual bool marketProfileShowValueArea() const noexcept = 0;
    [[nodiscard]] virtual bool marketProfileShowInitialBalance() const noexcept = 0;
    [[nodiscard]] virtual bool marketProfileShowOpenMidCurrent() const noexcept = 0;
    [[nodiscard]] virtual bool marketProfileShowVolumeProfile() const noexcept = 0;
    [[nodiscard]] virtual double marketProfilePoc() const noexcept = 0;
    [[nodiscard]] virtual double marketProfileVah() const noexcept = 0;
    [[nodiscard]] virtual double marketProfileVal() const noexcept = 0;
    [[nodiscard]] virtual double marketProfileIbHigh() const noexcept = 0;
    [[nodiscard]] virtual double marketProfileIbLow() const noexcept = 0;
    [[nodiscard]] virtual double marketProfileOpen() const noexcept = 0;
    [[nodiscard]] virtual double marketProfileMid() const noexcept = 0;
    [[nodiscard]] virtual double marketProfileLast() const noexcept = 0;
};

class MarketProfile final : public OverlayIndicator, public MarketProfileView {
public:
    struct BuildResult {
        std::vector<MarketProfileRow> rows;
        double poc = 0.0, vah = 0.0, val = 0.0;
        double ibHigh = 0.0, ibLow = 0.0;
        double open = 0.0, mid = 0.0, last = 0.0;
    };
    explicit MarketProfile(std::filesystem::path stateDirectory = {}, bool persistState = true);
    ~MarketProfile() override;

    [[nodiscard]] std::string_view name() const noexcept override { return "Time Profile"; }
    [[nodiscard]] bool usesFootprints() const noexcept override { return true; }
    void setActiveSymbol(std::string_view symbol) override;
    void updateVisibleRange(const CandleSeries& series, const FootprintView& footprints,
                            std::size_t first, std::size_t last) override;
    void commitVisibleRange() override;
    void invalidate() noexcept override;
    bool drawSettingsUi() override;
    [[nodiscard]] BuildResult buildFixedRange(const CandleSeries& series, const FootprintView& footprints,
                                               std::size_t first, std::size_t last) const;

    [[nodiscard]] const std::vector<MarketProfileRow>& marketProfileRows() const noexcept override { return m_rows; }
    [[nodiscard]] Color marketProfileLowColor() const noexcept override { return m_lowColor; }
    [[nodiscard]] Color marketProfileHighColor() const noexcept override { return m_highColor; }
    [[nodiscard]] Color marketProfilePocColor() const noexcept override { return m_pocColor; }
    [[nodiscard]] Color marketProfileValueAreaColor() const noexcept override { return m_valueAreaColor; }
    [[nodiscard]] Color marketProfileMarkerColor() const noexcept override { return m_markerColor; }
    [[nodiscard]] int marketProfileWidth() const noexcept override { return m_widthPixels; }
    [[nodiscard]] bool marketProfileSnapLeft() const noexcept override { return m_snapLeft; }
    [[nodiscard]] bool marketProfileShowLetters() const noexcept override { return m_showLetters; }
    [[nodiscard]] bool marketProfileShowSinglePrints() const noexcept override { return m_showSinglePrints; }
    [[nodiscard]] bool marketProfileShowPoc() const noexcept override { return m_showPoc; }
    [[nodiscard]] bool marketProfileShowValueArea() const noexcept override { return m_showValueArea; }
    [[nodiscard]] bool marketProfileShowInitialBalance() const noexcept override { return m_showInitialBalance; }
    [[nodiscard]] bool marketProfileShowOpenMidCurrent() const noexcept override { return m_showOpenMidCurrent; }
    [[nodiscard]] bool marketProfileShowVolumeProfile() const noexcept override { return m_showVolumeProfile; }
    [[nodiscard]] double marketProfilePoc() const noexcept override { return m_poc; }
    [[nodiscard]] double marketProfileVah() const noexcept override { return m_vah; }
    [[nodiscard]] double marketProfileVal() const noexcept override { return m_val; }
    [[nodiscard]] double marketProfileIbHigh() const noexcept override { return m_ibHigh; }
    [[nodiscard]] double marketProfileIbLow() const noexcept override { return m_ibLow; }
    [[nodiscard]] double marketProfileOpen() const noexcept override { return m_open; }
    [[nodiscard]] double marketProfileMid() const noexcept override { return m_mid; }
    [[nodiscard]] double marketProfileLast() const noexcept override { return m_last; }

protected:
    void onSettingsChanged() override;

private:
    [[nodiscard]] BuildResult build(const CandleSeries& series, const FootprintView& footprints,
                                    std::size_t first, std::size_t last, bool fixedRange = false) const;
    void loadSymbolSettings();
    void saveSymbolSettings() const;
    void loadColors();
    void saveColors() const;
    [[nodiscard]] std::filesystem::path symbolSettingsPath() const;
    [[nodiscard]] static std::string safeName(std::string_view name);

    std::filesystem::path m_stateDirectory;
    bool m_persistState = true;
    std::string m_activeSymbol;
    int m_bracketMinutes = 30;
    int m_profilePeriod = 0; // 0 daily, 1 weekly, 2 trailing composite
    int m_compositeSessions = 5;
    int m_initialBalancePeriods = 2;
    double m_tickSize = 0.05;
    int m_ticksPerRow = 1;
    int m_timezoneOffsetMinutes = 330;
    int m_sessionOpenMinute = 9 * 60 + 15;
    int m_sessionCloseMinute = 15 * 60 + 30;
    float m_valueAreaPercent = 70.0f;
    int m_widthPixels = 240;
    bool m_extendedHours = false;
    bool m_snapLeft = true;
    bool m_showLetters = true;
    bool m_showSinglePrints = true;
    bool m_showPoc = true;
    bool m_showValueArea = true;
    bool m_showInitialBalance = true;
    bool m_showOpenMidCurrent = false;
    bool m_showVolumeProfile = false;
    Color m_defaultLowColor{0.12f, 0.40f, 0.88f, 0.92f};
    Color m_defaultHighColor{0.20f, 0.88f, 0.68f, 0.95f};
    Color m_lowColor{0.12f, 0.40f, 0.88f, 0.92f};
    Color m_highColor{0.20f, 0.88f, 0.68f, 0.95f};
    Color m_pocColor{1.0f, 0.72f, 0.24f, 0.95f};
    Color m_valueAreaColor{0.30f, 0.58f, 0.92f, 0.18f};
    Color m_markerColor{0.90f, 0.92f, 0.96f, 0.75f};
    Color m_editLowColor{0.12f, 0.40f, 0.88f, 0.92f};
    Color m_editHighColor{0.20f, 0.88f, 0.68f, 0.95f};
    std::map<std::string, std::pair<Color, Color>> m_symbolColors;

    std::vector<MarketProfileRow> m_rows;
    double m_poc = 0.0, m_vah = 0.0, m_val = 0.0;
    double m_ibHigh = 0.0, m_ibLow = 0.0;
    double m_open = 0.0, m_mid = 0.0, m_last = 0.0;
    BuildResult m_pending;
    bool m_hasPending = false;
    bool m_forceRebuild = true;
    std::uint64_t m_cachedRevision = 0;
    std::uint64_t m_cachedFootprintRevision = 0;
    std::size_t m_cachedFirst = 0, m_cachedLast = 0, m_cachedSize = 0;
    TimestampNs m_cachedFirstTime = 0, m_cachedLastTime = 0;
};

} // namespace vc
