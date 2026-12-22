#include "ui/SettingsPanel.h"

#include <imgui.h>
#include <algorithm>

namespace vc {
namespace {

// Wraps ImGui::ColorEdit4 so callers work with vc::Color directly.
bool colorEdit(const char* label, Color& color)
{
    float rgba[4] = {color.r, color.g, color.b, color.a};
    const bool changed = ImGui::ColorEdit4(
        label, rgba,
        ImGuiColorEditFlags_NoInputs     |
        ImGuiColorEditFlags_AlphaPreview |
        ImGuiColorEditFlags_PickerHueWheel);
    if (changed) {
        color = Color{rgba[0], rgba[1], rgba[2], rgba[3]};
    }
    return changed;
}

void sectionHeader(const char* label)
{
    ImGui::Spacing();
    ImGui::TextDisabled("%s", label);
    ImGui::Separator();
}

} // namespace

// ---------------------------------------------------------------------------

void SettingsPanel::open() noexcept
{
    m_open      = true;
    m_firstOpen = true;
}

bool SettingsPanel::draw(AppConfig& config, bool& requestSave)
{
    requestSave = false;
    if (!m_open) {
        return false;
    }

    if (m_firstOpen) {
        const ImGuiIO& io = ImGui::GetIO();
        ImGui::SetNextWindowPos(
            ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f),
            ImGuiCond_Always,
            ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(430.0f, 480.0f), ImGuiCond_Always);
        m_firstOpen = false;
    }

    bool changed = false;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f, 12.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,   ImVec2(8.0f,  8.0f));

    constexpr ImGuiWindowFlags kFlags =
        ImGuiWindowFlags_NoCollapse;

    if (!ImGui::Begin("Chart Settings", &m_open, kFlags)) {
        ImGui::End();
        ImGui::PopStyleVar(2);
        return false;
    }

    if (ImGui::BeginTabBar("##settings_tabs")) {
        if (ImGui::BeginTabItem("Colors")) {
            changed |= drawColorsTab(config.style);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Candle & Grid")) {
            changed |= drawCandleTab(config.style);
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    if (ImGui::Button("Reset to Defaults", ImVec2(150.0f, 0.0f))) {
        config.style = ChartStyle{};
        changed = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Save to File", ImVec2(100.0f, 0.0f))) {
        requestSave = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Close", ImVec2(80.0f, 0.0f))) {
        m_open = false;
    }

    ImGui::End();
    ImGui::PopStyleVar(2);
    return changed;
}

// ---------------------------------------------------------------------------

bool SettingsPanel::drawColorsTab(ChartStyle& style)
{
    bool changed = false;

    sectionHeader("Candles");
    changed |= colorEdit("Bullish (up)",   style.bullish);
    changed |= colorEdit("Bearish (down)", style.bearish);

    sectionHeader("Chart Area");
    changed |= colorEdit("Background",     style.background);
    changed |= colorEdit("Grid",           style.grid);

    sectionHeader("Axes");
    changed |= colorEdit("Axis background", style.axisBackground);
    changed |= colorEdit("Axis text",       style.axisText);
    changed |= colorEdit("Axis border",     style.axisBorder);

    sectionHeader("Overlay");
    changed |= colorEdit("Crosshair",      style.crosshair);
    changed |= colorEdit("HUD text",       style.hudText);
    changed |= colorEdit("HUD background", style.hudBackground);

    return changed;
}

bool SettingsPanel::drawCandleTab(ChartStyle& style)
{
    bool changed = false;

    sectionHeader("Candle Geometry");
    if (ImGui::Checkbox("Footprint chart", &style.footprintEnabled)) {
        changed = true;
        if (style.footprintEnabled) style.clusterEnabled = style.tpoEnabled = false;
    }
    if (ImGui::Checkbox("Cluster chart", &style.clusterEnabled)) {
        changed = true;
        if (style.clusterEnabled) style.footprintEnabled = style.tpoEnabled = false;
    }
    if (ImGui::Checkbox("TPO candles", &style.tpoEnabled)) {
        changed = true;
        if (style.tpoEnabled) style.footprintEnabled = style.clusterEnabled = false;
    }
    sectionHeader("Footprint");
    changed |= ImGui::Checkbox("Highlight POC level", &style.footprintShowPoc);
    changed |= colorEdit("POC border color", style.footprintPocColor);
    int maxLevels = static_cast<int>(style.footprintMaxLevels);
    ImGui::SetNextItemWidth(76.0f);
    if (ImGui::InputInt("Max footprint levels", &maxLevels, 0, 0)) {
        maxLevels = std::clamp(maxLevels, 1, 12);
        style.footprintMaxLevels = static_cast<std::uint32_t>(maxLevels); changed = true;
    }
    int minTicks = static_cast<int>(style.footprintMinLevelTicks);
    int maxTicks = static_cast<int>(style.footprintMaxLevelTicks);
    ImGui::SetNextItemWidth(76.0f);
    if (ImGui::InputInt("Min level size (ticks)", &minTicks, 0, 0)) {
        minTicks = std::clamp(minTicks, 1, 1000);
        style.footprintMinLevelTicks = static_cast<std::uint32_t>(minTicks); changed = true;
    }
    ImGui::SetNextItemWidth(76.0f);
    if (ImGui::InputInt("Max level size (ticks)", &maxTicks, 0, 0)) {
        maxTicks = std::clamp(maxTicks, minTicks, 1000);
        style.footprintMaxLevelTicks = static_cast<std::uint32_t>(maxTicks); changed = true;
    }
    changed |= ImGui::SliderFloat("Body width ratio",
        &style.bodyWidthRatio,      0.10f, 1.00f, "%.2f");
    changed |= ImGui::SliderFloat("Wick width (px)",
        &style.wickWidthPixels,     0.50f, 4.00f, "%.1f px");
    changed |= ImGui::SliderFloat("Min body height (px)",
        &style.minBodyHeightPixels, 0.50f, 4.00f, "%.1f px");

    sectionHeader("Grid");
    changed |= ImGui::SliderFloat("Grid line width (px)",
        &style.gridLineWidthPixels, 0.50f, 3.00f, "%.1f px");

    sectionHeader("Axes");
    changed |= ImGui::SliderFloat("Price axis width",
        &style.priceAxisWidth,  40.0f, 160.0f, "%.0f px");
    changed |= ImGui::SliderFloat("Time axis height",
        &style.timeAxisHeight,  16.0f,  48.0f, "%.0f px");

    return changed;
}

} // namespace vc
