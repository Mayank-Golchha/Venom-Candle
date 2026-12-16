#include "tools/builtin/BuiltinTools.h"

namespace vc::tools {
namespace { class CursorTool final : public ChartTool {}; }
std::unique_ptr<ChartTool> createCursorTool() { return std::make_unique<CursorTool>(); }
} // namespace vc::tools
