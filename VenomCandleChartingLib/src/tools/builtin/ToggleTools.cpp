#include "tools/builtin/BuiltinTools.h"

namespace vc::tools {
namespace {
class ToggleTool final : public ChartTool {};
}
std::unique_ptr<ChartTool> createSnapTool() { return std::make_unique<ToggleTool>(); }
std::unique_ptr<ChartTool> createLockTool() { return std::make_unique<ToggleTool>(); }
std::unique_ptr<ChartTool> createSyncTool() { return std::make_unique<ToggleTool>(); }
} // namespace vc::tools
