#include "ui/IndicatorLegend.h"

#include <imgui.h>
#include <algorithm>
#include <cstdio>
#include <cmath>
#include <string>

#include "charts/Chart.h"
#include "indicators/api/OverlayIndicator.h"
#include "ui/ChartToolIcons.h"

namespace vc {

// Height of the OHLC HUD drawn by ChartOverlay above us (2 text lines + padding).
static constexpr float kOhlcBlockH = 56.0f;
static constexpr float kRowH       = 20.0f;   // px per row
static constexpr float kSwatchW    =  9.0f;   // color square
static constexpr float kIconW      = 16.0f;   // per icon button column

// ---------------------------------------------------------------------------
// Helpers — drawn via ImDrawList so no glyph-range dependency
// ---------------------------------------------------------------------------
namespace {

// Small × cross icon.
void drawCloseIcon(ImDrawList* dl, ImVec2 center, float sz, ImU32 col)
{
    const float h = sz * 0.42f;
    dl->AddLine({center.x - h, center.y - h}, {center.x + h, center.y + h}, col, 1.6f);
    dl->AddLine({center.x + h, center.y - h}, {center.x - h, center.y + h}, col, 1.6f);
}

bool drawSettingsHeader(const Indicator& indicator)
{
    const std::string_view name = indicator.name();
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%.*s Settings", static_cast<int>(name.size()), name.data());
    ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - 20.0f);
    const ImVec2 iconPos = ImGui::GetCursorScreenPos();
    const bool close = ImGui::InvisibleButton("##close_settings", {18.0f, 18.0f});
    const bool hovered = ImGui::IsItemHovered();
    drawCloseIcon(ImGui::GetWindowDrawList(), {iconPos.x + 9.0f, iconPos.y + 9.0f}, 12.0f,
                  hovered ? IM_COL32(255, 115, 115, 255) : IM_COL32(190, 195, 205, 230));
    if (hovered) ImGui::SetTooltip("Close");
    ImGui::Separator();
    return close;
}

} // namespace

// ---------------------------------------------------------------------------

LegendAction IndicatorLegend::draw(Chart& chart, const ChartLayout& layout)
{
    LegendAction action;
    auto& overlays = chart.overlays();

    // -----------------------------------------------------------------------
    // Collect every overlay so the active list stays complete even when an
    // indicator has been temporarily hidden.
    // -----------------------------------------------------------------------
    std::vector<int> visible;
    for (int i = 0; i < static_cast<int>(overlays.size()); ++i)
        visible.push_back(i);

    ImDrawList* dl        = ImGui::GetBackgroundDrawList();
    const ImGuiIO& io     = ImGui::GetIO();

    const float panelX    = static_cast<float>(layout.plot.x) + 8.0f;
    const float panelY    = static_cast<float>(layout.plot.y) + kOhlcBlockH + 4.0f;
    const float panelW    = 290.0f;
    const int   n         = static_cast<int>(visible.size());
    const float panelH    = kRowH * static_cast<float>(n) + 4.0f;

    // Dark background panel
    dl->AddRectFilled(
        {panelX - 4.0f, panelY - 2.0f},
        {panelX + panelW, panelY + panelH},
        IM_COL32(10, 11, 14, 160), 4.0f);

    // -----------------------------------------------------------------------
    // ImGui overlay window for interactive hit-testing
    // -----------------------------------------------------------------------
    ImGui::SetNextWindowPos ({panelX - 4.0f, panelY - 2.0f}, ImGuiCond_Always);
    ImGui::SetNextWindowSize({panelW + 4.0f, panelH          }, ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.0f);

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0.0f, 0.0f});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,   {0.0f, 0.0f});
    ImGui::PushStyleColor(ImGuiCol_WindowBg,         {0, 0, 0, 0});
    ImGui::PushStyleColor(ImGuiCol_Button,           {0, 0, 0, 0});
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered,    {1.f, 1.f, 1.f, 0.15f});
    ImGui::PushStyleColor(ImGuiCol_ButtonActive,     {1.f, 1.f, 1.f, 0.25f});

    constexpr ImGuiWindowFlags kWinFlags =
        ImGuiWindowFlags_NoDecoration    |
        ImGuiWindowFlags_NoNav           |
        ImGuiWindowFlags_NoMove          |
        ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoFocusOnAppearing;

    bool legendOpen = true;
    if (ImGui::Begin("##indicator_legend", &legendOpen, kWinFlags)) {

        for (int row = 0; row < n; ++row) {
            const int     i   = visible[row];
            auto&         ind = overlays[static_cast<std::size_t>(i)];

            const float rowY0 = panelY - 2.0f + 2.0f + static_cast<float>(row) * kRowH;
            const float rowY1 = rowY0 + kRowH;

            // Check if mouse is hovering this row
            const bool hovered = (io.MousePos.y >= rowY0 && io.MousePos.y < rowY1 &&
                                   io.MousePos.x >= panelX - 4.0f &&
                                   io.MousePos.x <  panelX + panelW);

            // Subtle row highlight on hover
            if (hovered) {
                dl->AddRectFilled(
                    {panelX - 4.0f, rowY0},
                    {panelX + panelW, rowY1},
                    IM_COL32(255, 255, 255, 18), 0.0f);
            }

            const float rowMidY  = rowY0 + kRowH * 0.5f;
            const float textBaseY = rowMidY - ImGui::GetTextLineHeight() * 0.5f;

            // --- Color swatch ---
            const Color  swCol = ind->legendColor();
            const ImU32  swC32 = IM_COL32(
                static_cast<int>(swCol.r * 255.f),
                static_cast<int>(swCol.g * 255.f),
                static_cast<int>(swCol.b * 255.f), 240);
            dl->AddRectFilled(
                {panelX + 2.0f, rowMidY - kSwatchW * 0.5f},
                {panelX + 2.0f + kSwatchW, rowMidY + kSwatchW * 0.5f},
                swC32, 2.0f);

            // --- Name + value text ---
            // Reserve room for two icon buttons on the right only when hovered
            const float textMaxX = panelX + panelW - (hovered ? kIconW * 2.0f + 6.0f : 4.0f);
            const float textX    = panelX + kSwatchW + 7.0f;

            dl->PushClipRect({textX, rowY0}, {textMaxX, rowY1}, true);
            std::string lbl = ind->legendLabel(chart.series());
            int duplicateNumber = 1;
            for (int previous = 0; previous < i; ++previous) {
                if (overlays[static_cast<std::size_t>(previous)]->name() == ind->name())
                    ++duplicateNumber;
            }
            if (duplicateNumber > 1) lbl += " #" + std::to_string(duplicateNumber);
            const ImU32 labelColor = ind->visible ? IM_COL32(210, 215, 225, 240)
                                                   : IM_COL32(130, 136, 148, 180);
            dl->AddText({textX, textBaseY}, labelColor, lbl.c_str());
            dl->PopClipRect();

            // --- Icon buttons (only on hover — TradingView style) ---
            if (hovered) {
                const float iconAreaX = panelX + panelW - kIconW * 2.0f - 4.0f;

                // Gear / settings button
                {
                    ImGui::SetCursorScreenPos({iconAreaX, rowY0});
                    char gearId[32];
                    std::snprintf(gearId, sizeof(gearId), "##gear%d", i);
                    const bool settOpen = (m_openSettingsIdx == i);
                    ImGui::PushStyleColor(ImGuiCol_Button,
                        settOpen ? ImVec4{0.3f,0.5f,1.0f,0.3f} : ImVec4{0,0,0,0});
                    if (ImGui::InvisibleButton(gearId, {kIconW, kRowH})) {
                        m_openPaneIdx = m_openPaneIndicatorIdx = -1;
                        m_openSettingsIdx = settOpen ? -1 : i;
                    }
                    ImGui::PopStyleColor();
                    const ImU32 gearCol = ImGui::IsItemHovered()
                        ? IM_COL32(200, 210, 255, 255)
                        : IM_COL32(160, 165, 180, 210);
                    icons::registerChartToolIcons();
                    icons::drawIcon(dl, "gear", iconAreaX + kIconW * 0.5f,
                                    rowMidY, 14.0f, gearCol);
                }

                // Close / remove button
                {
                    const float closeX = iconAreaX + kIconW + 2.0f;
                    ImGui::SetCursorScreenPos({closeX, rowY0});
                    char closeId[32];
                    std::snprintf(closeId, sizeof(closeId), "##close%d", i);
                    if (ImGui::InvisibleButton(closeId, {kIconW, kRowH})) {
                        action.removeOverlays.push_back(static_cast<std::size_t>(i));
                        if (m_openSettingsIdx == i) m_openSettingsIdx = -1;
                    }
                    const ImU32 closeCol = ImGui::IsItemHovered()
                        ? IM_COL32(255, 100, 100, 255)
                        : IM_COL32(190,  80,  80, 200);
                    drawCloseIcon(dl, {closeX + kIconW * 0.5f, rowMidY},
                                  kIconW * 0.65f, closeCol);
                }
            }
        }
    }
    ImGui::End();
    ImGui::PopStyleColor(4);
    ImGui::PopStyleVar(2);

    // -----------------------------------------------------------------------
    // Per-indicator settings popup
    // -----------------------------------------------------------------------
    if (m_openSettingsIdx >= 0 &&
        m_openSettingsIdx < static_cast<int>(overlays.size())) {

        auto& ind = overlays[static_cast<std::size_t>(m_openSettingsIdx)];

        // Find row for Y offset
        int row = 0;
        for (int r = 0; r < n; ++r)
            if (visible[r] == m_openSettingsIdx) { row = r; break; }

        const std::string winId = "##indsettings_" + std::to_string(m_openSettingsIdx);

        const float popX = panelX + panelW + 6.0f;
        const float popY = panelY + static_cast<float>(row) * kRowH;

        const bool compact = ind->name() == "Big Trades";
        const float settingsWidth = compact ? 440.0f : 480.0f;
        ImGui::SetNextWindowSize({settingsWidth, 0.0f}, ImGuiCond_Appearing);
        const auto* viewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos({std::clamp(popX, viewport->WorkPos.x,
            std::max(viewport->WorkPos.x, viewport->WorkPos.x + viewport->WorkSize.x - settingsWidth)), popY}, ImGuiCond_Appearing);
        ImGui::SetNextWindowBgAlpha(0.96f);

        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {12.0f, compact ? 8.0f : 10.0f});
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,   { 8.0f, compact ? 4.0f : 6.0f});

        bool open = true;
        const ImGuiWindowFlags kPopFlags =
            ImGuiWindowFlags_NoTitleBar |
            ImGuiWindowFlags_NoCollapse |
            ImGuiWindowFlags_NoSavedSettings;

        if (ImGui::Begin(winId.c_str(), &open, kPopFlags)) {
            if (drawSettingsHeader(*ind)) open = false;
            if (open) ind->drawSettingsUi();
            ImGui::Spacing();
            if (ImGui::Button("Apply", {80.0f, 0.0f}))
                ind->applySettings();
        }
        ImGui::End();
        ImGui::PopStyleVar(2);

        if (!open) m_openSettingsIdx = -1;
    }

    // Pane indicators get their own compact legend row inside each pane.
    // Settings and removal are available on hover, matching overlay controls.
    const auto& panes = chart.panes();
    for (std::size_t pi = 0; pi < panes.size() && pi < layout.panes.size(); ++pi) {
        const auto& pane = panes[pi];
        const auto& rect = layout.panes[pi].plot;
        if (!pane.visible || rect.empty()) continue;
        const std::string controlsId = "##pane_controls_" + std::to_string(pi);
        ImGui::SetNextWindowPos({static_cast<float>(rect.x), static_cast<float>(rect.y)}, ImGuiCond_Always);
        ImGui::SetNextWindowSize({static_cast<float>(rect.w), static_cast<float>(rect.h)}, ImGuiCond_Always);
        ImGui::SetNextWindowBgAlpha(0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0.0f, 0.0f});
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, {0, 0, 0, 0});
        ImGui::Begin(controlsId.c_str(), nullptr,
            ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
            ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
            ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoScrollWithMouse);
        for (std::size_t ii = 0; ii < pane.indicators().size(); ++ii) {
            const auto& ind = pane.indicators()[ii];
            if (!ind->visible) continue;
            const float rowY = static_cast<float>(rect.y) + 3.0f + static_cast<float>(ii) * 18.0f;
            const float right = static_cast<float>(rect.right()) - 5.0f;
            const float closeX = right - kIconW;
            const float gearX = closeX - kIconW - 2.0f;
            const float textX = static_cast<float>(rect.x) + 7.0f;
            const float textRight = gearX - 4.0f;
            const bool hovered = io.MousePos.y >= rowY && io.MousePos.y < rowY + kRowH &&
                                 io.MousePos.x >= textX && io.MousePos.x <= right;
            const float midY = rowY + kRowH * 0.5f;
            if (hovered) {
                dl->AddRectFilled({textX - 3.0f, rowY}, {right, rowY + kRowH},
                                  IM_COL32(255, 255, 255, 18), 2.0f);
            }
            const Color sw = ind->legendColor();
            dl->AddRectFilled({textX, midY - 4.0f}, {textX + 8.0f, midY + 4.0f},
                IM_COL32(static_cast<int>(sw.r * 255.0f), static_cast<int>(sw.g * 255.0f),
                         static_cast<int>(sw.b * 255.0f), 240), 2.0f);
            const std::string label = ind->legendLabel(chart.series());
            dl->PushClipRect({textX + 13.0f, rowY}, {textRight, rowY + kRowH}, true);
            dl->AddText({textX + 13.0f, rowY + 3.0f}, IM_COL32(210, 215, 225, 240), label.c_str());
            dl->PopClipRect();

            if (hovered) {
                ImGui::SetCursorScreenPos({gearX, rowY});
                char gearId[48];
                std::snprintf(gearId, sizeof(gearId), "##pane_gear_%zu_%zu", pi, ii);
                const bool selected = m_openPaneIdx == static_cast<int>(pi) &&
                                      m_openPaneIndicatorIdx == static_cast<int>(ii);
                if (ImGui::InvisibleButton(gearId, {kIconW, kRowH})) {
                    m_openSettingsIdx = -1;
                    if (selected) { m_openPaneIdx = m_openPaneIndicatorIdx = -1; }
                    else { m_openPaneIdx = static_cast<int>(pi); m_openPaneIndicatorIdx = static_cast<int>(ii); }
                }
                icons::registerChartToolIcons();
                icons::drawIcon(dl, "gear", gearX + kIconW * 0.5f, midY, 14.0f,
                    ImGui::IsItemHovered() ? IM_COL32(200, 210, 255, 255) : IM_COL32(160, 165, 180, 210));

                ImGui::SetCursorScreenPos({closeX, rowY});
                char closeId[48];
                std::snprintf(closeId, sizeof(closeId), "##pane_close_%zu_%zu", pi, ii);
                if (ImGui::InvisibleButton(closeId, {kIconW, kRowH})) {
                    action.removePaneIndicators.emplace_back(pi, ii);
                    if (m_openPaneIdx == static_cast<int>(pi) && m_openPaneIndicatorIdx == static_cast<int>(ii))
                        m_openPaneIdx = m_openPaneIndicatorIdx = -1;
                }
                drawCloseIcon(dl, {closeX + kIconW * 0.5f, midY}, kIconW * 0.65f,
                    ImGui::IsItemHovered() ? IM_COL32(255, 100, 100, 255) : IM_COL32(190, 80, 80, 200));
            }
        }
        ImGui::End();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar(2);
    }

    if (m_openPaneIdx >= 0 && m_openPaneIdx < static_cast<int>(panes.size()) &&
        m_openPaneIndicatorIdx >= 0 &&
        m_openPaneIndicatorIdx < static_cast<int>(panes[static_cast<std::size_t>(m_openPaneIdx)].indicators().size())) {
        auto& ind = panes[static_cast<std::size_t>(m_openPaneIdx)]
                        .indicators()[static_cast<std::size_t>(m_openPaneIndicatorIdx)];
        const auto& paneRect = layout.panes[static_cast<std::size_t>(m_openPaneIdx)].plot;
        const std::string winId = "##pane_settings_" + std::to_string(m_openPaneIdx) + "_" + std::to_string(m_openPaneIndicatorIdx);
        ImGui::SetNextWindowSize({480.0f, 0.0f}, ImGuiCond_Appearing);
        ImGui::SetNextWindowPos({static_cast<float>(paneRect.x + paneRect.w) - 486.0f,
                                 static_cast<float>(paneRect.y) + 24.0f}, ImGuiCond_Appearing);
        bool open = true;
        if (ImGui::Begin(winId.c_str(), &open, ImGuiWindowFlags_NoTitleBar |
                         ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
            if (drawSettingsHeader(*ind)) open = false;
            if (open) ind->drawSettingsUi();
            ImGui::Spacing();
            if (ImGui::Button("Apply", {80.0f, 0.0f}))
                ind->applySettings();
        }
        ImGui::End();
        if (!open) m_openPaneIdx = m_openPaneIndicatorIdx = -1;
    }

    // Apply removals in reverse index order
    std::sort(action.removeOverlays.rbegin(), action.removeOverlays.rend());
    action.removeOverlays.erase(
        std::unique(action.removeOverlays.begin(), action.removeOverlays.end()),
        action.removeOverlays.end());
    std::sort(action.removePaneIndicators.rbegin(), action.removePaneIndicators.rend());
    action.removePaneIndicators.erase(
        std::unique(action.removePaneIndicators.begin(), action.removePaneIndicators.end()),
        action.removePaneIndicators.end());

    return action;
}

} // namespace vc
