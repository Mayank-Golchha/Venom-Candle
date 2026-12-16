#pragma once

#include <filesystem>
#include <string>
#include "indicators/api/OverlayIndicator.h"

namespace vc {

class OiWallsView {
public:
    virtual ~OiWallsView() = default;
    virtual double callWallPrice() const noexcept = 0;
    virtual double putWallPrice() const noexcept = 0;
    virtual double callWallOi() const noexcept = 0;
    virtual double putWallOi() const noexcept = 0;
};

class OiWalls final : public OverlayIndicator, public OiWallsView {
public:
    explicit OiWalls(std::filesystem::path settingsPath = {});
    [[nodiscard]] std::string_view name() const noexcept override { return "OI Walls"; }
    [[nodiscard]] bool usesOptionChain() const noexcept override { return true; }
    void setActiveSymbol(std::string_view symbol) override;
    void updateOptionChain(const CandleSeries&, const OptionChain&, std::string_view, TimestampNs) override;
    void invalidate() noexcept override;
    double callWallPrice() const noexcept override { return m_callPrice; }
    double putWallPrice() const noexcept override { return m_putPrice; }
    double callWallOi() const noexcept override { return m_callOi; }
    double putWallOi() const noexcept override { return m_putOi; }
protected:
    void onSettingsChanged() override;
private:
    void loadSettings();
    void saveSettings() const;
    double m_callPrice = 0.0, m_putPrice = 0.0;
    double m_callOi = 0.0, m_putOi = 0.0;
    int m_expiryFilter = 1;
    int m_refreshSeconds = 10;
    std::filesystem::path m_settingsPath;
    std::string m_underlying;
    TimestampNs m_lastUpdate = 0;
};

} // namespace vc
