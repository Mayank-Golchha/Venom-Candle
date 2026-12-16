#include "ui/TimeframeToolbar.h"

#include <imgui.h>
#include <array>
#include <cstring>

#include "charts/ChartLayout.h"

namespace vc {

namespace {

struct TfEntry { const char* label; Timeframe tf; };
static constexpr std::array<TfEntry, 7> kEntries = {{
    {"1m",  Timeframe::minutes(1)},
    {"5m",  Timeframe::minutes(5)},
    {"15m", Timeframe::minutes(15)},
    {"30m", Timeframe::minutes(30)},
    {"1h",  Timeframe::hours(1)},
    {"4h",  Timeframe::hours(4)},
    {"1D",  Timeframe::days(1)},
}};

} // namespace

TimeframeAction TimeframeToolbar::draw(const Timeframe& current,
                                        const ChartLayout& layout)
{
    TimeframeAction action;

    // Overlay window pinned to the top-right of the plot area.
    const float winW  = 420.0f;
    const float winH  = 24.0f;
    const float plotR = static_cast<float>(layout.plot.x + layout.plot.w);
    const float plotY = static_cast<float>(layout.plot.y);

    ImGui::SetNextWindowPos({plotR - winW - 4.0f, plotY + 4.0f}, ImGuiCond_Always);
    ImGui::SetNextWindowSize({winW, winH}, ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.0f);

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {2.0f, 2.0f});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,   {3.0f, 2.0f});
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,  {5.0f, 2.0f});
    ImGui::PushStyleColor(ImGuiCol_Button,
                          ImVec4{0.14f, 0.17f, 0.24f, 0.80f});
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                          ImVec4{0.22f, 0.28f, 0.42f, 0.95f});
    ImGui::PushStyleColor(ImGuiCol_ButtonActive,
                          ImVec4{0.25f, 0.50f, 0.75f, 1.00f});

    constexpr ImGuiWindowFlags kFlags =
        ImGuiWindowFlags_NoDecoration    |
        ImGuiWindowFlags_NoNav           |
        ImGuiWindowFlags_NoMove          |
        ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoFocusOnAppearing;

    if (ImGui::Begin("##tf_toolbar", nullptr, kFlags)) {
        for (const auto& entry : kEntries) {
            const bool active = (current == entry.tf);

            if (active) {
                ImGui::PushStyleColor(ImGuiCol_Button,
                    ImVec4{0.20f, 0.45f, 0.80f, 1.00f});
                ImGui::PushStyleColor(ImGuiCol_Text,
                    ImVec4{1.0f, 1.0f, 1.0f, 1.0f});
            } else {
                ImGui::PushStyleColor(ImGuiCol_Text,
                    ImVec4{0.72f, 0.76f, 0.84f, 0.90f});
                // dummy second push so we always pop 2.
                ImGui::PushStyleColor(ImGuiCol_Text,
                    ImVec4{0.72f, 0.76f, 0.84f, 0.90f});
            }

            if (ImGui::Button(entry.label)) {
                if (!active) {
                    action.changed      = true;
                    action.newTimeframe = entry.tf;
                }
            }
            ImGui::PopStyleColor(2);
            ImGui::SameLine();
        }
    }
    ImGui::End();

    ImGui::PopStyleColor(3);
    ImGui::PopStyleVar(3);

    return action;
}

} // namespace vc
