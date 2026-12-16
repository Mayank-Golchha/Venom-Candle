#pragma once

#include <filesystem>
#include <string>
#include <vector>
#include "indicators/api/OverlayIndicator.h"

namespace vc {

struct OiProfileLevel { double strike = 0.0, callOi = 0.0, putOi = 0.0; };
class OiProfileView {
public:
    virtual ~OiProfileView() = default;
    virtual const std::vector<OiProfileLevel>& oiProfileLevels() const noexcept = 0;
};
class OiProfile final : public OverlayIndicator, public OiProfileView {
public:
    explicit OiProfile(std::filesystem::path settingsPath = {});
    std::string_view name() const noexcept override { return "OI Profile"; }
    bool usesOptionChain() const noexcept override { return true; }
    void setActiveSymbol(std::string_view symbol) override;
    void updateOptionChain(const CandleSeries&, const OptionChain&, std::string_view, TimestampNs) override;
    void invalidate() noexcept override { m_lastUpdate = 0; }
    const std::vector<OiProfileLevel>& oiProfileLevels() const noexcept override { return m_levels; }
protected:
    void onSettingsChanged() override;
private:
    void loadSettings();
    void saveSettings() const;
    std::filesystem::path m_settingsPath;
    std::vector<OiProfileLevel> m_levels;
    std::string m_underlying;
    int m_expiryFilter = 1, m_refreshSeconds = 10;
    TimestampNs m_lastUpdate = 0;
};
} // namespace vc
