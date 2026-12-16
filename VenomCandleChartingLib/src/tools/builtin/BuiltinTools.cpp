#include "tools/builtin/BuiltinTools.h"

#include "tools/ToolManager.h"

namespace vc::tools {

void registerBuiltinTools(ToolManager& manager)
{
    manager.registerTool({"cursor", "Cursor", "cursor", {}, {}, ToolRole::Selection}, createCursorTool);
    manager.registerTool({"trend-line", "Trend Line", "trend-line", {}, {}, ToolRole::Drawing}, createTrendLineTool);
    manager.registerTool({"horizontal-line", "Horizontal Line", "horizontal-lines", "trend-line", "LINES", ToolRole::Drawing}, createHorizontalLineTool);
    manager.registerTool({"ray", "Ray", "ray", "trend-line", "LINES", ToolRole::Drawing}, createRayTool);
    manager.registerTool({"extended-line", "Extended Line", "extended-line", "trend-line", "LINES", ToolRole::Drawing}, createExtendedLineTool);
    manager.registerTool({"vertical-line", "Vertical Line", "vertical-line", "trend-line", "LINES", ToolRole::Drawing}, createVerticalLineTool);
    manager.registerTool({"horizontal-ray", "Horizontal Ray", "horizontal-ray", "trend-line", "LINES", ToolRole::Drawing}, createHorizontalRayTool);
    manager.registerTool({"cross-line", "Cross Line", "cross-line", "trend-line", "LINES", ToolRole::Drawing}, createCrossLineTool);
    manager.registerTool({"info-line", "Info Line", "info-line", "trend-line", "LINES", ToolRole::Drawing}, createInfoLineTool);
    manager.registerTool({"trend-angle", "Trend Angle", "trend-angle", "trend-line", "LINES", ToolRole::Drawing}, createTrendAngleTool);
    manager.registerTool({"fibonacci", "Fibonacci Retracement", "horizontal-lines", {}, {}, ToolRole::Drawing}, createFibonacciTool);
    manager.registerTool({"wave", "Polyline", "wave", {}, {}, ToolRole::Drawing}, createPolylineTool);
    manager.registerTool({"long-short", "Long/Short Position", "long-short", {}, {}, ToolRole::Drawing}, createLongShortTool);
    manager.registerTool({"short-position", "Short Position", "short-position", "long-short", "POSITIONS", ToolRole::Drawing}, createShortPositionTool);
    manager.registerTool({"date-price-range", "Date & Price Range", "date-price-range", "long-short", "MEASUREMENTS", ToolRole::Drawing}, createDatePriceRangeTool);
    manager.registerTool({"magnifier", "Magnifier", "magnifier", "long-short", "MEASUREMENTS", ToolRole::Drawing, false, true}, createMagnifierTool);
    manager.registerTool({"anchored-vwap", "Anchored VWAP", "anchored-vwap", "long-short", "VOLUME", ToolRole::Drawing}, createAnchoredVwapTool);
    manager.registerTool({"volume-profile", "Fixed Range Volume Profile", "volume-profile", "long-short", "VOLUME", ToolRole::Drawing}, createVolumeProfileTool);
    manager.registerTool({"fixed-range-time-profile", "Fixed Range Time Profile", "fixed-range-time-profile", "long-short", "VOLUME", ToolRole::Drawing}, createFixedRangeTimeProfileTool);
    manager.registerTool({"brush", "Brush", "brush", {}, {}, ToolRole::Drawing}, createBrushTool);
    manager.registerTool({"rectangle", "Rectangle", "rectangle", "brush", "SHAPES", ToolRole::Drawing}, createRectangleTool);
    manager.registerTool({"type", "Text", "type", {}, {}, ToolRole::Drawing}, createTextTool);
    manager.registerTool({"flag", "Flag", "flag", {}, {}, ToolRole::Drawing}, createFlagTool);
    manager.registerTool({"ruler", "Ruler", "ruler", {}, {}, ToolRole::Drawing}, createRulerTool);
    manager.registerTool({"eraser", "Eraser", "eraser", {}, {}, ToolRole::Drawing, true}, createEraserTool);
    manager.registerTool({"magnet", "Magnet Snap", "magnet", {}, {}, ToolRole::ToggleSnap}, createSnapTool);
    manager.registerTool({"pen-lock", "Lock Drawings", "pen-lock", {}, {}, ToolRole::ToggleLock}, createLockTool);
    manager.registerTool({"pen-sync", "Sync Drawings", "pen-sync", {}, {}, ToolRole::ToggleSync}, createSyncTool);
}

} // namespace vc::tools
