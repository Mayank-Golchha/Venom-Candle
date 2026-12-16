#pragma once

#include <optional>
#include <string>
#include <string_view>

struct ImDrawList;

namespace vc::icons {

using IconPainter = void (*)(ImDrawList*, float centerX, float centerY,
                             float size, unsigned int color);

// Registers the SVG source for the chart drawing toolbar's icon set.
// The current ImGui renderer draws these glyphs natively for crisp scaling.
void registerChartToolIcons();
// Register an additional icon before registering a tool that references it.
// svgMarkup is retained for export/other render backends; painter draws in ImGui.
bool registerIcon(std::string id, std::string svgMarkup, IconPainter painter);
[[nodiscard]] std::optional<std::string_view> iconMarkup(std::string_view id);
void drawIcon(ImDrawList* drawList, std::string_view id, float centerX,
              float centerY, float size, unsigned int color);

} // namespace vc::icons
