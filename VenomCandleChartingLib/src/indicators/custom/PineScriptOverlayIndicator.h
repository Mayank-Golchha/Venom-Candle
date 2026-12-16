#pragma once

#include <memory>
#include <string>

#include "indicators/api/OverlayIndicator.h"
#include "pine/ast.hpp"

namespace vc {

// Runs a compiled Pine indicator marked overlay=true on the price chart.
class PineScriptOverlayIndicator final : public OverlayIndicator {
public:
    PineScriptOverlayIndicator(std::shared_ptr<pine::Program> program, std::string scriptName);

    [[nodiscard]] std::string_view name() const noexcept override { return m_scriptName; }
    [[nodiscard]] bool usesFootprints() const noexcept override { return true; }
    [[nodiscard]] std::string legendLabel(const CandleSeries& series) const override;

protected:
    void computeAll(const CandleSeries& series, const FootprintView& footprints) override;

private:
    std::shared_ptr<pine::Program> m_program;
    std::string m_scriptName;
    std::string m_runtimeError;
};

} // namespace vc
