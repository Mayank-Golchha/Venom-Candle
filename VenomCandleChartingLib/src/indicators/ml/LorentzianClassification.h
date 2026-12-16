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

enum class LorentzianSignalDirection { Short = -1, Long = 1 };

struct LorentzianSignal {
    TimestampNs time = 0;
    LorentzianSignalDirection direction = LorentzianSignalDirection::Long;
    double prediction = 0.0;
    double kernel = 0.0;
};

struct LorentzianBarResult {
    TimestampNs time = 0;
    double prediction = 0.0;
    int direction = 0;
    double kernel = 0.0;
    bool startLong = false;
    bool startShort = false;
};

class LorentzianClassificationView {
public:
    virtual ~LorentzianClassificationView() = default;
    [[nodiscard]] virtual const std::vector<LorentzianBarResult>& lorentzianResults() const noexcept = 0;
    [[nodiscard]] virtual Color lorentzianRisingColor() const noexcept = 0;
    [[nodiscard]] virtual Color lorentzianFallingColor() const noexcept = 0;
};

// Lorentzian Classification overlay. Historical initialization and each
// completed-candle update are serialized on its background worker.
class LorentzianClassification final : public OverlayIndicator, public LorentzianClassificationView {
public:
    LorentzianClassification(MarketDataSource* source, InstrumentCatalog instruments,
                             Instrument initialInstrument);
    ~LorentzianClassification() override;

    [[nodiscard]] std::string_view name() const noexcept override { return "Lorentzian Classification"; }
    void setActiveSymbol(std::string_view symbol) override;
    [[nodiscard]] std::string legendLabel(const CandleSeries& series) const override;
    [[nodiscard]] const std::vector<LorentzianSignal>& signals() const noexcept { return m_signals; }
    [[nodiscard]] const std::vector<LorentzianBarResult>& lorentzianResults() const noexcept override
    { return m_barResults; }
    [[nodiscard]] Color lorentzianRisingColor() const noexcept override { return m_risingColor; }
    [[nodiscard]] Color lorentzianFallingColor() const noexcept override { return m_fallingColor; }

protected:
    void computeAll(const CandleSeries& series) override;
    bool computeIncremental(const CandleSeries& series, std::size_t fromIndex) override;
    void onSettingsChanged() override;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
    std::vector<LorentzianSignal> m_signals;
    std::vector<LorentzianBarResult> m_barResults;
    std::string m_status = "Loading history";
    int m_neighborsCount = 8;
    Color m_risingColor{0.17f, 0.82f, 0.57f, 1.0f};
    Color m_fallingColor{0.95f, 0.30f, 0.27f, 1.0f};
};

} // namespace vc
