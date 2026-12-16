#include "ui/LayoutPresetPicker.h"

#include <array>
#include <cstdio>
#include <string_view>

#include <imgui.h>

namespace vc {
namespace {
struct Preset { const char* id; };
constexpr std::array<Preset, 8> kPresets{{
    {"layout-1"}, {"layout-2-horizontal"}, {"layout-2-vertical"},
    {"layout-3-left-large"}, {"layout-3-top-large"}, {"layout-4-grid"},
    {"layout-5-left-tall"}, {"layout-5-right-tall"}
}};
constexpr ImU32 kIcon = IM_COL32(196, 201, 211, 255);
constexpr float kButton = 32.0f;

void drawPresetIcon(ImDrawList* draw, const ImVec2& origin, const char* id, float size)
{
    const float scale = size / 24.0f;
    const auto p = [&](float x, float y) { return ImVec2{origin.x + x * scale, origin.y + y * scale}; };
    const float stroke = 1.45f * scale;
    draw->AddRect(p(3, 3), p(21, 21), kIcon, 2.0f * scale, 0, stroke);
    if (std::string_view(id) == "layout-2-horizontal") draw->AddLine(p(12, 3), p(12, 21), kIcon, stroke);
    else if (std::string_view(id) == "layout-2-vertical") draw->AddLine(p(3, 12), p(21, 12), kIcon, stroke);
    else if (std::string_view(id) == "layout-3-left-large") {
        draw->AddLine(p(14, 3), p(14, 21), kIcon, stroke); draw->AddLine(p(14, 12), p(21, 12), kIcon, stroke);
    } else if (std::string_view(id) == "layout-3-top-large") {
        draw->AddLine(p(3, 14), p(21, 14), kIcon, stroke); draw->AddLine(p(12, 14), p(12, 21), kIcon, stroke);
    } else if (std::string_view(id) == "layout-4-grid") {
        draw->AddLine(p(12, 3), p(12, 21), kIcon, stroke); draw->AddLine(p(3, 12), p(21, 12), kIcon, stroke);
    } else if (std::string_view(id) == "layout-5-left-tall") {
        draw->AddLine(p(9, 3), p(9, 21), kIcon, stroke);
        draw->AddLine(p(15, 3), p(15, 21), kIcon, stroke);
        draw->AddLine(p(9, 12), p(21, 12), kIcon, stroke);
    } else if (std::string_view(id) == "layout-5-right-tall") {
        draw->AddLine(p(9, 3), p(9, 21), kIcon, stroke);
        draw->AddLine(p(15, 3), p(15, 21), kIcon, stroke);
        draw->AddLine(p(3, 12), p(15, 12), kIcon, stroke);
    }
}
}

std::optional<LayoutPreset> LayoutPresetPicker::draw()
{
    std::optional<LayoutPreset> chosen;
    const ImVec2 buttonPos = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton("##layout_presets", {kButton, 28.0f});
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (hovered || m_open)
        draw->AddRectFilled(buttonPos, {buttonPos.x + kButton, buttonPos.y + 28.0f},
                            m_open ? IM_COL32(55, 61, 72, 255) : IM_COL32(43, 48, 57, 255), 5.0f);
    drawPresetIcon(draw, {buttonPos.x + 4.0f, buttonPos.y + 2.0f}, "layout-4-grid", 24.0f);
    if (hovered) ImGui::SetTooltip("Layouts");
    if (clicked) m_open = !m_open;
    if (!m_open) return chosen;

    const ImVec2 popupPos{buttonPos.x, buttonPos.y + 34.0f};
    constexpr ImVec2 popupSize{210.0f, 208.0f};
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const bool mouseInButton = mouse.x >= buttonPos.x && mouse.x <= buttonPos.x + kButton &&
                               mouse.y >= buttonPos.y && mouse.y <= buttonPos.y + 28.0f;
    const bool mouseInPopup = mouse.x >= popupPos.x && mouse.x <= popupPos.x + popupSize.x &&
                              mouse.y >= popupPos.y && mouse.y <= popupPos.y + popupSize.y;
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !mouseInButton && !mouseInPopup) {
        m_open = false;
        return chosen;
    }

    ImGui::SetNextWindowPos(popupPos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(popupSize, ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {8.0f, 8.0f});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {4.0f, 4.0f});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 7.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(24, 26, 31, 252));
    ImGui::PushStyleColor(ImGuiCol_Border, IM_COL32(55, 59, 68, 255));
    const auto flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                       ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                       ImGuiWindowFlags_NoNavFocus;
    if (ImGui::Begin("##layout_preset_popup", nullptr, flags)) {
        ImDrawList* popupDraw = ImGui::GetWindowDrawList();
        for (std::size_t i = 0; i < kPresets.size(); ++i) {
            if (i != 0 && i % 3 != 0) ImGui::SameLine();
            ImGui::PushID(static_cast<int>(i));
            const ImVec2 itemPos = ImGui::GetCursorScreenPos();
            const bool selected = ImGui::InvisibleButton("##preset", {59.0f, 58.0f});
            const bool itemHovered = ImGui::IsItemHovered();
            if (itemHovered) popupDraw->AddRectFilled(itemPos, {itemPos.x + 59.0f, itemPos.y + 58.0f}, IM_COL32(45, 49, 57, 255), 5.0f);
            drawPresetIcon(popupDraw, {itemPos.x + 18.0f, itemPos.y + 3.0f}, kPresets[i].id, 24.0f);
            if(itemHovered && i==6) ImGui::SetTooltip("5 charts · tall chart on the left");
            if(itemHovered && i==7) ImGui::SetTooltip("5 charts · tall chart on the right");
            if (selected) {
                std::printf("Layout preset clicked: %s\n", kPresets[i].id);
                std::fflush(stdout);
                constexpr LayoutPreset presets[] = {LayoutPreset::OnePanel, LayoutPreset::TwoHorizontal,
                    LayoutPreset::TwoVertical, LayoutPreset::ThreeLeft, LayoutPreset::ThreeTop,
                    LayoutPreset::FourPanelGrid, LayoutPreset::FiveLeftTall, LayoutPreset::FiveRightTall};
                chosen = presets[i];
                m_open = false;
            }
            ImGui::PopID();
        }
    }
    ImGui::End();
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(3);
    return chosen;
}

} // namespace vc
