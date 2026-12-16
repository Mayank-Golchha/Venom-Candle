#include "ui/tools/DOMWindow.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

#include <imgui.h>

#include "charts/Chart.h"

namespace vc {
namespace {
constexpr auto kSnapshotInterval = std::chrono::milliseconds(50);
constexpr std::size_t kMaximumSnapshotRows = 2048;
constexpr float kRowHeight = 20.0f;

} // namespace

void DOMWindow::draw(const Chart& chart, bool& open, const Rect* embeddedBounds,
                     std::string_view embeddedId)
{
    if (!open) return;
    const bool embedded = embeddedBounds != nullptr;
    std::string title = "DOM###dom_" + std::to_string(m_instanceId);
    if (embedded && !embeddedId.empty()) title += "_" + std::string(embeddedId);
    if (embedded) {
        ImGui::SetNextWindowPos({static_cast<float>(embeddedBounds->x), static_cast<float>(embeddedBounds->y)}, ImGuiCond_Always);
        ImGui::SetNextWindowSize({static_cast<float>(embeddedBounds->w), static_cast<float>(embeddedBounds->h)}, ImGuiCond_Always);
    } else {
        ImGui::SetNextWindowSize({430.0f, 620.0f}, ImGuiCond_FirstUseEver);
    }
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse |
        (embedded ? ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoTitleBar : 0);
    if (ImGui::Begin(title.c_str(), embedded ? nullptr : &open, flags)) {
        const auto now = std::chrono::steady_clock::now();
        if (m_lastSnapshot.time_since_epoch().count() == 0 || now - m_lastSnapshot >= kSnapshotInterval) {
            const MarketDepthView snapshot = chart.marketDepth();
            if (snapshot.revision() != m_revision) {
                const auto levels = snapshot.levels();
                const std::size_t count = std::min(levels.size(), kMaximumSnapshotRows);
                m_levels.assign(levels.end() - static_cast<std::ptrdiff_t>(count), levels.end());
                m_revision = snapshot.revision();
            }
            m_lastSnapshot = now;
        }

        ImGui::TextColored({0.65f, 0.70f, 0.78f, 1.0f}, "%s  |  %s",
            chart.config().symbol.c_str(), chart.config().timeframe.toString().c_str());
        ImGui::SameLine();
        ImGui::TextDisabled("%zu levels", m_levels.size());
        const double lastPrice = chart.series().empty() ? 0.0 : chart.series().back().close;
        ImGui::Separator();
        if (m_levels.empty()) {
            ImGui::TextDisabled("Waiting for market depth");
            ImGui::TextWrapped("This instrument or data feed may not provide an order book.");
        } else if (ImGui::BeginTable("##dom_ladder", 5,
                   ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_ScrollY |
                   ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg,
                   ImGui::GetContentRegionAvail())) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("Bid", ImGuiTableColumnFlags_WidthStretch, 1.0f);
            ImGui::TableSetupColumn("Bids", ImGuiTableColumnFlags_WidthStretch, 0.72f);
            ImGui::TableSetupColumn("Price", ImGuiTableColumnFlags_WidthStretch, 1.0f);
            ImGui::TableSetupColumn("Asks", ImGuiTableColumnFlags_WidthStretch, 0.72f);
            ImGui::TableSetupColumn("Ask", ImGuiTableColumnFlags_WidthStretch, 1.0f);
            ImGui::TableHeadersRow();

            double maxBid = 0.0, maxAsk = 0.0;
            for (const auto& level : m_levels) { maxBid = std::max(maxBid, level.bidSize); maxAsk = std::max(maxAsk, level.askSize); }
            for (std::size_t i = m_levels.size(); i-- > 0;) {
                const auto& level = m_levels[i];
                const float bidStrength = maxBid > 0.0 ? static_cast<float>(level.bidSize / maxBid) : 0.0f;
                const float askStrength = maxAsk > 0.0 ? static_cast<float>(level.askSize / maxAsk) : 0.0f;
                ImGui::TableNextRow(ImGuiTableRowFlags_None, kRowHeight);
                const bool atLastPrice = lastPrice > 0.0 && std::abs(level.price - lastPrice) <=
                    std::max(std::abs(lastPrice) * 1e-8, 1e-8);
                if (atLastPrice) ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, IM_COL32(132, 99, 28, 220));
                ImGui::TableNextColumn();
                ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, IM_COL32(28, 110, 82, static_cast<int>(35 + 125 * bidStrength)));
                if (level.bidSize > 0) ImGui::Text("%.4g", level.bidSize); else ImGui::TextDisabled("—");
                ImGui::TableNextColumn(); if (level.bidOrders >= 0) ImGui::TextDisabled("%d", level.bidOrders); else ImGui::TextDisabled("—");
                ImGui::TableNextColumn(); ImGui::TextColored(atLastPrice ? ImVec4{1.0f, 0.82f, 0.33f, 1.0f} : ImVec4{0.88f, 0.90f, 0.94f, 1.0f}, "%.8g", level.price);
                ImGui::TableNextColumn(); if (level.askOrders >= 0) ImGui::TextDisabled("%d", level.askOrders); else ImGui::TextDisabled("—");
                ImGui::TableNextColumn();
                ImGui::TableSetBgColor(ImGuiTableBgTarget_CellBg, IM_COL32(135, 46, 58, static_cast<int>(35 + 125 * askStrength)));
                if (level.askSize > 0) ImGui::Text("%.4g", level.askSize); else ImGui::TextDisabled("—");
            }
            ImGui::EndTable();
        }
    }
    ImGui::End();
}
} // namespace vc
