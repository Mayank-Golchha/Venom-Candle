#include "ui/tools/ToolsMenu.h"

#include <algorithm>
#include <initializer_list>

#include <imgui.h>

namespace vc {

void ToolsMenu::draw(bool& showDOM, unsigned& newDOMWindows,
                     bool& showTimeAndSales, unsigned& newTimeAndSalesWindows,
                     bool supportsOptions, bool& showOptionsChain,
                     unsigned& newOptionsChainWindows, bool& showStraddleChart,
                     unsigned& newStraddleChartWindows, bool& showVannaCharm,
                     unsigned& newVannaCharmWindows, bool& showOptionHeatmap,
                     unsigned& newOptionHeatmapWindows, bool& showOptionsFlow,
                     unsigned& newOptionsFlowWindows, bool& restoreChartRequested)
{
    ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.08f);
    const bool toolsClicked = ImGui::Button("Tools");
    ImGui::PopFont();
    if (toolsClicked) ImGui::OpenPopup("##available_tools");
    const ImVec2 buttonMin = ImGui::GetItemRectMin();
    const ImVec2 headerPos = ImGui::GetWindowPos();
    const float headerBottom = headerPos.y + ImGui::GetWindowSize().y;
    ImGui::SetNextWindowPos({buttonMin.x, headerBottom}, ImGuiCond_Appearing);
    if (!ImGui::BeginPopup("##available_tools")) return;

    const float plusWidth = 24.0f;
    const float availableWidth = ImGui::GetContentRegionAvail().x;
    if (ImGui::Selectable("Chart")) {
        restoreChartRequested = true;
        ImGui::CloseCurrentPopup();
    }

    // Embedded tools replace the content of the selected chart pane. Keep
    // their choices exclusive for that pane while allowing tools in other
    // panes to remain open.
    const auto chooseTool = [](bool& selected, std::initializer_list<bool*> others) {
        selected = !selected;
        if (selected) {
            for (bool* other : others) *other = false;
        }
    };

    if (ImGui::Selectable("DOM", showDOM, ImGuiSelectableFlags_None,
                          ImVec2{std::max(0.0f, availableWidth - plusWidth - 4.0f), ImGui::GetFrameHeight()})) {
        chooseTool(showDOM, {&showTimeAndSales, &showOptionsChain, &showOptionsFlow,
                             &showOptionHeatmap, &showVannaCharm, &showStraddleChart});
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine(0.0f, 4.0f);
    ImGui::PushID("dom_new_window");
    if (ImGui::Button("+", {plusWidth, ImGui::GetFrameHeight()})) {
        ++newDOMWindows;
        ImGui::CloseCurrentPopup();
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Open DOM in a new window");
    ImGui::PopID();

    if (ImGui::Selectable("Time & Sales", showTimeAndSales, ImGuiSelectableFlags_None,
                          ImVec2{std::max(0.0f, availableWidth - plusWidth - 4.0f), ImGui::GetFrameHeight()})) {
        chooseTool(showTimeAndSales, {&showDOM, &showOptionsChain, &showOptionsFlow,
                                      &showOptionHeatmap, &showVannaCharm, &showStraddleChart});
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine(0.0f, 4.0f);
    ImGui::PushID("time_sales_new_window");
    if (ImGui::Button("+", {plusWidth, ImGui::GetFrameHeight()})) {
        ++newTimeAndSalesWindows;
        ImGui::CloseCurrentPopup();
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Open in a new window");
    ImGui::PopID();

    if (supportsOptions) {
        if (ImGui::Selectable("Options Chain", showOptionsChain, ImGuiSelectableFlags_None,
                              ImVec2{std::max(0.0f, availableWidth - plusWidth - 4.0f), ImGui::GetFrameHeight()})) {
            chooseTool(showOptionsChain, {&showDOM, &showTimeAndSales, &showOptionsFlow,
                                          &showOptionHeatmap, &showVannaCharm, &showStraddleChart});
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine(0.0f, 4.0f);
        ImGui::PushID("options_chain_new_window");
        if (ImGui::Button("+", {plusWidth, ImGui::GetFrameHeight()})) {
            ++newOptionsChainWindows;
            ImGui::CloseCurrentPopup();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Open in a new window");
        ImGui::PopID();

        if (ImGui::Selectable("Options Flow", showOptionsFlow, ImGuiSelectableFlags_None,
                              ImVec2{std::max(0.0f, availableWidth - plusWidth - 4.0f), ImGui::GetFrameHeight()})) {
            chooseTool(showOptionsFlow, {&showDOM, &showTimeAndSales, &showOptionsChain,
                                         &showOptionHeatmap, &showVannaCharm, &showStraddleChart});
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine(0.0f, 4.0f);
        ImGui::PushID("options_flow_new_window");
        if (ImGui::Button("+", {plusWidth, ImGui::GetFrameHeight()})) {
            ++newOptionsFlowWindows;
            ImGui::CloseCurrentPopup();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Open in a new window");
        ImGui::PopID();

        if (ImGui::Selectable("Option Heatmap", showOptionHeatmap, ImGuiSelectableFlags_None,
                              ImVec2{std::max(0.0f, availableWidth - plusWidth - 4.0f), ImGui::GetFrameHeight()})) {
            chooseTool(showOptionHeatmap, {&showDOM, &showTimeAndSales, &showOptionsChain,
                                           &showOptionsFlow, &showVannaCharm, &showStraddleChart});
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine(0.0f, 4.0f);
        ImGui::PushID("option_heatmap_new_window");
        if (ImGui::Button("+", {plusWidth, ImGui::GetFrameHeight()})) {
            ++newOptionHeatmapWindows;
            ImGui::CloseCurrentPopup();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Open in a new window");
        ImGui::PopID();

        if (ImGui::Selectable("Vanna / Charm Exposure", showVannaCharm, ImGuiSelectableFlags_None,
                              ImVec2{std::max(0.0f, availableWidth - plusWidth - 4.0f), ImGui::GetFrameHeight()})) {
            chooseTool(showVannaCharm, {&showDOM, &showTimeAndSales, &showOptionsChain,
                                        &showOptionsFlow, &showOptionHeatmap, &showStraddleChart});
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine(0.0f, 4.0f);
        ImGui::PushID("vanna_charm_new_window");
        if (ImGui::Button("+", {plusWidth, ImGui::GetFrameHeight()})) {
            ++newVannaCharmWindows;
            ImGui::CloseCurrentPopup();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Open in a new window");
        ImGui::PopID();

        if (ImGui::Selectable("Straddle / Strangle Chart", showStraddleChart, ImGuiSelectableFlags_None,
                              ImVec2{std::max(0.0f, availableWidth - plusWidth - 4.0f), ImGui::GetFrameHeight()})) {
            chooseTool(showStraddleChart, {&showDOM, &showTimeAndSales, &showOptionsChain,
                                           &showOptionsFlow, &showOptionHeatmap, &showVannaCharm});
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine(0.0f, 4.0f);
        ImGui::PushID("straddle_chart_new_window");
        if (ImGui::Button("+", {plusWidth, ImGui::GetFrameHeight()})) {
            ++newStraddleChartWindows;
            ImGui::CloseCurrentPopup();
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Open in a new window");
        ImGui::PopID();
    }

    ImGui::EndPopup();
}

} // namespace vc
