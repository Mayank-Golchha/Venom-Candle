#pragma once

#include <memory>

#include "tools/Tool.h"

namespace vc::tools {

std::unique_ptr<ChartTool> createCursorTool();
std::unique_ptr<ChartTool> createTrendLineTool();
std::unique_ptr<ChartTool> createHorizontalLineTool();
std::unique_ptr<ChartTool> createFibonacciTool();
std::unique_ptr<ChartTool> createRayTool();
std::unique_ptr<ChartTool> createExtendedLineTool();
std::unique_ptr<ChartTool> createVerticalLineTool();
std::unique_ptr<ChartTool> createHorizontalRayTool();
std::unique_ptr<ChartTool> createCrossLineTool();
std::unique_ptr<ChartTool> createInfoLineTool();
std::unique_ptr<ChartTool> createTrendAngleTool();
std::unique_ptr<ChartTool> createPolylineTool();
std::unique_ptr<ChartTool> createBrushTool();
std::unique_ptr<ChartTool> createRectangleTool();
std::unique_ptr<ChartTool> createLongShortTool();
std::unique_ptr<ChartTool> createShortPositionTool();
std::unique_ptr<ChartTool> createDatePriceRangeTool();
std::unique_ptr<ChartTool> createMagnifierTool();
std::unique_ptr<ChartTool> createAnchoredVwapTool();
std::unique_ptr<ChartTool> createVolumeProfileTool();
std::unique_ptr<ChartTool> createFixedRangeTimeProfileTool();
std::unique_ptr<ChartTool> createTextTool();
std::unique_ptr<ChartTool> createFlagTool();
std::unique_ptr<ChartTool> createRulerTool();
std::unique_ptr<ChartTool> createEraserTool();
std::unique_ptr<ChartTool> createSnapTool();
std::unique_ptr<ChartTool> createLockTool();
std::unique_ptr<ChartTool> createSyncTool();

} // namespace vc::tools
