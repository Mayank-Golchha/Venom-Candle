#pragma once

#include "venom/scanner/config.h"
#include "venom/scanner/indicators.h"
#include "venom/scanner/result.h"

#include <memory>
#include <string>
#include <string_view>

namespace vc::scanner {

struct ExpressionProgram; // opaque compiled representation

struct CompileOptions {
    const ScannerConfig* config = nullptr;
    const IndicatorEngine* indicators = nullptr;
};

// An immutable compiled expression. Compilation happens once; the same object
// can be evaluated by any number of scanners and threads.
class CompiledExpression {
public:
    CompiledExpression() = default;
    explicit CompiledExpression(std::shared_ptr<const ExpressionProgram> program);

    [[nodiscard]] bool empty() const noexcept { return !m_program; }
    [[nodiscard]] const std::string& text() const noexcept;
    [[nodiscard]] const ExpressionProgram* program() const noexcept { return m_program.get(); }

private:
    std::shared_ptr<const ExpressionProgram> m_program;
};

[[nodiscard]] Result<CompiledExpression> compileExpression(std::string_view text,
                                                           const CompileOptions& options = {});

[[nodiscard]] bool isTimeframeName(std::string_view name);
[[nodiscard]] Timeframe timeframeFromName(std::string_view name, Timeframe fallback = Timeframe::Day1);

} // namespace vc::scanner
