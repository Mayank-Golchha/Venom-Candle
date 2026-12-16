// Red / black visual language for the Venom Candle terminal.
#pragma once

#include <imgui.h>

namespace vc::terminal::theme {

// Palette -------------------------------------------------------------------
inline constexpr ImU32 kAccent      = IM_COL32(226, 31, 49, 255);   // crimson
inline constexpr ImU32 kAccentHot   = IM_COL32(255, 64, 84, 255);
inline constexpr ImU32 kAccentDim   = IM_COL32(120, 16, 28, 255);
inline constexpr ImU32 kText        = IM_COL32(236, 237, 241, 255);
inline constexpr ImU32 kTextMuted   = IM_COL32(142, 146, 158, 255);
inline constexpr ImU32 kTextFaint   = IM_COL32(92, 95, 105, 255);
inline constexpr ImU32 kSurface     = IM_COL32(17, 17, 21, 255);
inline constexpr ImU32 kSurfaceHot  = IM_COL32(28, 16, 20, 255);
inline constexpr ImU32 kBorder      = IM_COL32(44, 22, 28, 255);
inline constexpr ImU32 kOk          = IM_COL32(64, 196, 132, 255);

// Applies the global red/black ImGui style. Call once after CreateContext().
void apply();

// Full-window backdrop: near-black gradient, subtle grid, crimson glow.
void backdrop(ImDrawList* drawList, const ImVec2& pos, const ImVec2& size, float time);

// Centred text at an arbitrary pixel size (dynamic font atlas).
void centeredText(const ImVec2& areaMin, float areaWidth, float y,
                  const char* text, ImU32 color, float size);

// Buttons -------------------------------------------------------------------
bool accentButton(const char* label, const ImVec2& size = ImVec2(0.0f, 0.0f));
bool ghostButton(const char* label, const ImVec2& size = ImVec2(0.0f, 0.0f));

} // namespace vc::terminal::theme
