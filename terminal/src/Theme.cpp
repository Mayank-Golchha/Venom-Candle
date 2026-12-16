#include "Theme.h"

#include <cmath>

namespace vc::terminal::theme {

namespace {
ImVec4 vec4(ImU32 color)
{
    return ImGui::ColorConvertU32ToFloat4(color);
}
} // namespace

void apply()
{
    ImGui::StyleColorsDark();

    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding    = 16.0f;
    style.ChildRounding     = 14.0f;
    style.FrameRounding     = 9.0f;
    style.PopupRounding     = 16.0f;
    style.GrabRounding      = 9.0f;
    style.TabRounding       = 9.0f;
    style.ScrollbarRounding = 12.0f;

    style.WindowBorderSize = 0.0f;
    style.ChildBorderSize  = 1.0f;
    style.FrameBorderSize  = 0.0f;
    style.PopupBorderSize  = 1.0f;

    style.WindowPadding    = ImVec2(24.0f, 22.0f);
    style.FramePadding     = ImVec2(13.0f, 9.0f);
    style.ItemSpacing      = ImVec2(12.0f, 10.0f);
    style.ItemInnerSpacing = ImVec2(10.0f, 7.0f);
    style.ScrollbarSize    = 12.0f;
    style.GrabMinSize      = 12.0f;

    ImVec4* colors = style.Colors;
    colors[ImGuiCol_Text]                  = vec4(kText);
    colors[ImGuiCol_TextDisabled]          = vec4(kTextMuted);
    colors[ImGuiCol_WindowBg]              = vec4(IM_COL32(10, 10, 13, 255));
    colors[ImGuiCol_ChildBg]               = vec4(IM_COL32(13, 13, 17, 255));
    colors[ImGuiCol_PopupBg]               = vec4(IM_COL32(15, 13, 17, 252));
    colors[ImGuiCol_Border]                = vec4(kBorder);
    colors[ImGuiCol_BorderShadow]          = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    colors[ImGuiCol_FrameBg]               = vec4(IM_COL32(23, 23, 29, 255));
    colors[ImGuiCol_FrameBgHovered]        = vec4(IM_COL32(34, 25, 30, 255));
    colors[ImGuiCol_FrameBgActive]         = vec4(IM_COL32(45, 26, 33, 255));
    colors[ImGuiCol_TitleBg]               = vec4(IM_COL32(12, 10, 13, 255));
    colors[ImGuiCol_TitleBgActive]         = vec4(IM_COL32(24, 12, 16, 255));
    colors[ImGuiCol_TitleBgCollapsed]      = vec4(IM_COL32(10, 10, 13, 255));
    colors[ImGuiCol_MenuBarBg]             = vec4(IM_COL32(13, 12, 15, 255));
    colors[ImGuiCol_ScrollbarBg]           = vec4(IM_COL32(10, 10, 13, 200));
    colors[ImGuiCol_ScrollbarGrab]         = vec4(IM_COL32(70, 32, 40, 255));
    colors[ImGuiCol_ScrollbarGrabHovered]  = vec4(IM_COL32(110, 30, 42, 255));
    colors[ImGuiCol_ScrollbarGrabActive]   = vec4(kAccentDim);
    colors[ImGuiCol_CheckMark]             = vec4(kAccentHot);
    colors[ImGuiCol_SliderGrab]            = vec4(kAccent);
    colors[ImGuiCol_SliderGrabActive]      = vec4(kAccentHot);
    colors[ImGuiCol_Button]                = vec4(IM_COL32(150, 22, 34, 255));
    colors[ImGuiCol_ButtonHovered]         = vec4(kAccent);
    colors[ImGuiCol_ButtonActive]          = vec4(kAccentHot);
    colors[ImGuiCol_Header]                = vec4(IM_COL32(62, 18, 26, 255));
    colors[ImGuiCol_HeaderHovered]         = vec4(IM_COL32(110, 26, 38, 255));
    colors[ImGuiCol_HeaderActive]          = vec4(kAccentDim);
    colors[ImGuiCol_Separator]             = vec4(IM_COL32(52, 24, 30, 255));
    colors[ImGuiCol_SeparatorHovered]      = vec4(kAccentDim);
    colors[ImGuiCol_SeparatorActive]       = vec4(kAccent);
    colors[ImGuiCol_ResizeGrip]            = vec4(IM_COL32(90, 26, 36, 120));
    colors[ImGuiCol_ResizeGripHovered]     = vec4(kAccentDim);
    colors[ImGuiCol_ResizeGripActive]      = vec4(kAccent);
    colors[ImGuiCol_Tab]                   = vec4(IM_COL32(22, 16, 19, 255));
    colors[ImGuiCol_TabHovered]            = vec4(kAccentDim);
    colors[ImGuiCol_TabSelected]           = vec4(IM_COL32(74, 20, 30, 255));
    colors[ImGuiCol_PlotLines]             = vec4(kAccentHot);
    colors[ImGuiCol_PlotLinesHovered]      = vec4(IM_COL32(255, 140, 150, 255));
    colors[ImGuiCol_PlotHistogram]         = vec4(kAccent);
    colors[ImGuiCol_PlotHistogramHovered]  = vec4(kAccentHot);
    colors[ImGuiCol_TableHeaderBg]         = vec4(IM_COL32(22, 15, 18, 255));
    colors[ImGuiCol_TableBorderStrong]     = vec4(IM_COL32(48, 24, 30, 255));
    colors[ImGuiCol_TableBorderLight]      = vec4(IM_COL32(34, 20, 24, 255));
    colors[ImGuiCol_TextSelectedBg]        = vec4(IM_COL32(226, 31, 49, 70));
    colors[ImGuiCol_DragDropTarget]        = vec4(kAccentHot);
    colors[ImGuiCol_NavCursor]             = vec4(kAccent);
    colors[ImGuiCol_ModalWindowDimBg]      = ImVec4(0.0f, 0.0f, 0.0f, 0.72f);

    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.IniFilename = nullptr;
}

void backdrop(ImDrawList* drawList, const ImVec2& pos, const ImVec2& size, float time)
{
    if (drawList == nullptr || size.x <= 0.0f || size.y <= 0.0f) return;

    const ImVec2 max{pos.x + size.x, pos.y + size.y};
    drawList->AddRectFilledMultiColor(pos, max,
        IM_COL32(6, 6, 9, 255),   // top-left
        IM_COL32(9, 6, 9, 255),   // top-right
        IM_COL32(26, 5, 11, 255), // bottom-right (crimson cast)
        IM_COL32(5, 4, 6, 255));  // bottom-left

    // Faint technical grid.
    constexpr float kGrid = 78.0f;
    for (float x = pos.x; x < max.x; x += kGrid)
        drawList->AddLine(ImVec2(x, pos.y), ImVec2(x, max.y), IM_COL32(255, 255, 255, 4));
    for (float y = pos.y; y < max.y; y += kGrid)
        drawList->AddLine(ImVec2(pos.x, y), ImVec2(max.x, y), IM_COL32(255, 255, 255, 4));

    // Slow crimson glow bleeding in from the top-right.
    const float pulse = 0.5f + 0.5f * std::sin(time * 0.55f);
    const ImVec2 glow{pos.x + size.x * 0.82f, pos.y - size.y * 0.04f};
    for (int i = 7; i >= 1; --i) {
        const float radius = 90.0f + static_cast<float>(i) * 86.0f;
        const int alpha = static_cast<int>(2.0f + static_cast<float>(7 - i) * 0.7f + pulse * 2.5f);
        drawList->AddCircleFilled(glow, radius, IM_COL32(198, 22, 46, alpha), 64);
    }

    // Bottom-left ember.
    const ImVec2 ember{pos.x + size.x * 0.08f, max.y + size.y * 0.10f};
    for (int i = 5; i >= 1; --i)
        drawList->AddCircleFilled(ember, 120.0f + static_cast<float>(i) * 70.0f,
                                  IM_COL32(150, 18, 34, 2 + (5 - i)), 48);

    // Crisp crimson hairline along the top edge.
    drawList->AddRectFilled(pos, ImVec2(max.x, pos.y + 2.0f), IM_COL32(226, 31, 49, 130));
    drawList->AddRectFilled(ImVec2(pos.x, max.y - 1.0f), max, IM_COL32(0, 0, 0, 180));
}

void centeredText(const ImVec2& areaMin, float areaWidth, float y,
                  const char* text, ImU32 color, float size)
{
    if (text == nullptr) return;
    ImGui::PushFont(nullptr, size);
    const ImVec2 extent = ImGui::CalcTextSize(text);
    ImGui::SetCursorScreenPos(ImVec2(areaMin.x + (areaWidth - extent.x) * 0.5f, y));
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(color));
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

bool accentButton(const char* label, const ImVec2& size)
{
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.84f, 0.10f, 0.16f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.95f, 0.14f, 0.21f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(1.0f, 0.22f, 0.29f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 9.0f);
    const bool pressed = ImGui::Button(label, size);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(4);
    return pressed;
}

bool ghostButton(const char* label, const ImVec2& size)
{
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.09f, 0.09f, 0.11f, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.16f, 0.08f, 0.11f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.24f, 0.09f, 0.14f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(kTextMuted));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 9.0f);
    const bool pressed = ImGui::Button(label, size);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(4);
    return pressed;
}

} // namespace vc::terminal::theme
