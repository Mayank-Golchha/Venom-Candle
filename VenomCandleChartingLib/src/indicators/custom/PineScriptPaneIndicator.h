#pragma once

#include <memory>
#include <string>

#include "indicators/api/PaneIndicator.h"
#include "pine/ast.hpp"

namespace vc {

// Runs one already-compiled Pine program in an indicator pane. Footprint
// totals are exposed to the script as buy_volume, sell_volume, delta and
// delta_percent series.
class PineScriptPaneIndicator final : public PaneIndicator {
public:
    PineScriptPaneIndicator(std::shared_ptr<pine::Program> program, std::string scriptName);

    [[nodiscard]] std::string_view name() const noexcept override { return m_scriptName; }
    [[nodiscard]] bool usesFootprints() const noexcept override { return true; }
    [[nodiscard]] std::string legendLabel(const CandleSeries& series) const override;
    void computeValueRange(double& outMin, double& outMax) const override;

protected:
    void computeAll(const CandleSeries& series, const FootprintView& footprints) override;

private:
    std::shared_ptr<pine::Program> m_program;
    std::string m_scriptName;
    std::string m_runtimeError;
};

} // namespace vc
