#pragma once

#include <cstdint>
#include <imgui.h>

namespace vc::ui {

inline void drawWatermark(bool& showAbout, ImTextureID appIcon)
{
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    constexpr float left = 44.0f;
    constexpr float bottom = 36.0f;
    constexpr float markSize = 30.0f;
    const ImVec2 buttonSize{36.0f, 36.0f};

    ImGui::SetNextWindowPos({left, display.y - buttonSize.y - bottom}, ImGuiCond_Always);
    ImGui::SetNextWindowSize(buttonSize, ImGuiCond_Always);
    if (ImGui::Begin("##venomcandle-watermark", nullptr,
            ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground |
            ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
            ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav)) {
        ImGui::SetCursorPos({0.0f, 0.0f});
        ImGui::InvisibleButton("##open-about", buttonSize);
        const bool hovered = ImGui::IsItemHovered();
        if (ImGui::IsItemClicked()) showAbout = !showAbout;
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImVec2 mark{left + 3.0f, display.y - buttonSize.y - bottom + 3.0f};
        if (appIcon != 0)
            draw->AddImage(appIcon, mark, {mark.x + markSize, mark.y + markSize},
                           {0.0f, 0.0f}, {1.0f, 1.0f},
                           hovered ? IM_COL32(255, 255, 255, 255) : IM_COL32(225, 225, 225, 220));
        if (hovered) ImGui::SetTooltip("About VenomCandle");
    }
    ImGui::End();

    if (!showAbout) return;
    ImGui::SetNextWindowPos({left, display.y - 118.0f}, ImGuiCond_Always);
    ImGui::SetNextWindowSize({224.0f, 0.0f}, ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {14.0f, 12.0f});
    ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(25, 27, 32, 248));
    ImGui::PushStyleColor(ImGuiCol_Border, IM_COL32(70, 74, 83, 255));
    if (ImGui::Begin("VenomCandle", &showAbout,
            ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize |
            ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing)) {
        ImGui::TextDisabled("Made by Mayank Golchha");
    }
    ImGui::End();
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(2);
}

} // namespace vc::ui
