#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "data/Instrument.h"
#include "indicators/api/OverlayIndicator.h"

namespace vc {

class MarketDataSource;
class CandleSeries;

struct Venom930Projection {
    bool withMove = false;
    double price = 0.0;
    double probability = 0.0;
};

struct Venom930DayLevels {
    int ymd = 0;
    double orh = 0.0;
    double orl = 0.0;
    double mid = 0.0;
    double stopUpBreak = 0.0;
    double stopDownBreak = 0.0;
    std::vector<Venom930Projection> projections;
};

class Venom930BreakoutView {
public:
    virtual ~Venom930BreakoutView() = default;
    [[nodiscard]] virtual const std::vector<Venom930DayLevels>& venom930Levels() const noexcept = 0;
    [[nodiscard]] virtual bool showOpeningRange() const noexcept = 0;
    [[nodiscard]] virtual bool showMidpoint() const noexcept = 0;
    [[nodiscard]] virtual bool showProjections() const noexcept = 0;
    [[nodiscard]] virtual bool showProtection() const noexcept = 0;
    [[nodiscard]] virtual Color openingRangeColor() const noexcept = 0;
    [[nodiscard]] virtual Color withMoveColor() const noexcept = 0;
    [[nodiscard]] virtual Color againstMoveColor() const noexcept = 0;
    [[nodiscard]] virtual Color protectionColor() const noexcept = 0;
};

class Venom930Breakout final : public OverlayIndicator, public Venom930BreakoutView {
public:
    Venom930Breakout(MarketDataSource* source, InstrumentCatalog instruments,
                     Instrument initialInstrument);
    ~Venom930Breakout() override;

    [[nodiscard]] std::string_view name() const noexcept override { return "Venom 930 Breakout"; }
    void setActiveSymbol(std::string_view symbol) override;
    [[nodiscard]] std::string legendLabel(const CandleSeries& series) const override;
    bool drawSettingsUi() override;
    void refresh();

    [[nodiscard]] const std::vector<Venom930DayLevels>& venom930Levels() const noexcept override
    { return m_levels; }
    [[nodiscard]] bool showOpeningRange() const noexcept override { return m_showOpeningRange; }
    [[nodiscard]] bool showMidpoint() const noexcept override { return m_showMidpoint; }
    [[nodiscard]] bool showProjections() const noexcept override { return m_showProjections; }
    [[nodiscard]] bool showProtection() const noexcept override { return m_showProtection; }
    [[nodiscard]] Color openingRangeColor() const noexcept override { return m_openingRangeColor; }
    [[nodiscard]] Color withMoveColor() const noexcept override { return m_withMoveColor; }
    [[nodiscard]] Color againstMoveColor() const noexcept override { return m_againstMoveColor; }
    [[nodiscard]] Color protectionColor() const noexcept override { return m_protectionColor; }

protected:
    void computeAll(const CandleSeries& series) override;
    bool computeIncremental(const CandleSeries& series, std::size_t fromIndex) override;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
    std::vector<Venom930DayLevels> m_levels;
    std::string m_status = "Loading history";
    bool m_showOpeningRange = true;
    bool m_showMidpoint = false;
    bool m_showProjections = true;
    bool m_showProtection = true;
    Color m_openingRangeColor{0.62f, 0.68f, 0.75f, 0.52f};
    Color m_withMoveColor{0.17f, 0.82f, 0.57f, 0.95f};
    Color m_againstMoveColor{0.96f, 0.48f, 0.24f, 0.95f};
    Color m_protectionColor{0.92f, 0.30f, 0.32f, 0.95f};
};

} // namespace vc

