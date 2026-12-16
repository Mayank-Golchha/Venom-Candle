#include "ui/tools/TimeAndSalesWindow.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <ctime>

#include <imgui.h>

#include "charts/Chart.h"

namespace vc {
namespace {
constexpr std::size_t kVisibleTrades = 120;
constexpr float kTitleBarHeight = 38.0f;

void drawWindowIcon(ImDrawList* draw, const ImVec2& min, const ImVec2& max, int kind, ImU32 color)
{
    const float cx = (min.x + max.x) * 0.5f;
    const float cy = (min.y + max.y) * 0.5f;
    if (kind == 0) { // minimize
        draw->AddLine({cx - 5.0f, cy + 3.0f}, {cx + 5.0f, cy + 3.0f}, color, 1.5f);
    } else if (kind == 1) { // maximize / restore
        draw->AddRect({cx - 5.0f, cy - 5.0f}, {cx + 5.0f, cy + 5.0f}, color, 1.0f, 0, 1.3f);
    } else {
        draw->AddLine({cx - 4.0f, cy - 4.0f}, {cx + 4.0f, cy + 4.0f}, color, 1.5f);
        draw->AddLine({cx + 4.0f, cy - 4.0f}, {cx - 4.0f, cy + 4.0f}, color, 1.5f);
    }
}

bool titleButton(const char* id, int kind, ImU32 tint = IM_COL32(190, 198, 211, 255))
{
    const bool pressed = ImGui::InvisibleButton(id, {34.0f, kTitleBarHeight});
    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 max = ImGui::GetItemRectMax();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (ImGui::IsItemHovered())
        draw->AddRectFilled(min, max, IM_COL32(255, 255, 255, 18));
    drawWindowIcon(draw, min, max, kind, tint);
    return pressed;
}

std::string formatTime(TimestampNs timestamp, int offsetMinutes)
{
    using namespace std::chrono;
    const TimestampNs localTimestamp = timestamp + static_cast<TimestampNs>(offsetMinutes) * 60LL * 1'000'000'000LL;
    const sys_time<nanoseconds> point{nanoseconds{localTimestamp}};
    const auto day = floor<days>(point);
    const hh_mm_ss tod{point - day};
    const auto millis = duration_cast<milliseconds>(tod.subseconds()).count();
    char text[32];
    std::snprintf(text, sizeof(text), "%02lld:%02lld:%02lld.%03lld",
        static_cast<long long>(tod.hours().count()),
        static_cast<long long>(tod.minutes().count()),
        static_cast<long long>(tod.seconds().count()),
        static_cast<long long>(millis));
    return text;
}

} // namespace

void TimeAndSalesWindow::draw(const Chart& chart, VkDescriptorSet logo, bool& open,
                              const Rect* embeddedBounds, int timezoneOffsetMinutes,
                              std::string_view embeddedId)
{
    if (!open) return;

    ImGuiIO& io = ImGui::GetIO();
    const bool embedded = embeddedBounds != nullptr;
    if (embedded) {
        ImGui::SetNextWindowPos({static_cast<float>(embeddedBounds->x), static_cast<float>(embeddedBounds->y)}, ImGuiCond_Always);
        ImGui::SetNextWindowSize({static_cast<float>(embeddedBounds->w), static_cast<float>(embeddedBounds->h)}, ImGuiCond_Always);
    } else if (!m_hasNormalRect) {
        m_normalX = io.DisplaySize.x * 0.5f - 230.0f + static_cast<float>(m_instanceId % 6) * 28.0f;
        m_normalY = io.DisplaySize.y * 0.5f - 260.0f + static_cast<float>(m_instanceId % 6) * 24.0f;
        m_hasNormalRect = true;
    }
    if (!embedded && m_restoreNormalRect && !m_maximized && !m_minimized) {
        ImGui::SetNextWindowPos({m_normalX, m_normalY}, ImGuiCond_Always);
        ImGui::SetNextWindowSize({m_normalW, m_normalH}, ImGuiCond_Always);
        m_restoreNormalRect = false;
    } else if (!embedded && !m_maximized && !m_minimized && ImGui::GetCurrentContext()) {
        ImGui::SetNextWindowPos({m_normalX, m_normalY}, ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize({m_normalW, m_normalH}, ImGuiCond_FirstUseEver);
    }
    if (!embedded && m_maximized) {
        ImGui::SetNextWindowPos({0.0f, 0.0f}, ImGuiCond_Always);
        ImGui::SetNextWindowSize(io.DisplaySize, ImGuiCond_Always);
    }
    if (!embedded && m_minimized) {
        const float width = m_maximized ? io.DisplaySize.x : 310.0f;
        ImGui::SetNextWindowSize({width, kTitleBarHeight + 12.0f}, ImGuiCond_Always);
    }

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse
        | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar;
    if (embedded)
        flags |= ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoBringToFrontOnFocus;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {8.0f, 6.0f});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 7.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, {0.055f, 0.063f, 0.075f, 1.0f});
    ImGui::PushStyleColor(ImGuiCol_Border, {0.20f, 0.23f, 0.28f, 1.0f});

    std::string windowId = "Time & Sales###time_and_sales_" + std::to_string(m_instanceId);
    if (embedded && !embeddedId.empty()) windowId += "_" + std::string(embeddedId);
    if (ImGui::Begin(windowId.c_str(), embedded ? nullptr : &open, flags)) {
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImVec2 windowPos = ImGui::GetWindowPos();
        const ImVec2 windowSize = ImGui::GetWindowSize();
        const ImVec2 titleMin = windowPos;
        const ImVec2 titleMax{windowPos.x + windowSize.x, windowPos.y + kTitleBarHeight};
        if (!embedded) {
            draw->AddRectFilled(titleMin, titleMax, IM_COL32(23, 27, 34, 255), 7.0f,
                                ImDrawFlags_RoundCornersTop);
            if (logo)
                ImGui::GetWindowDrawList()->AddImage(static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(logo)),
                    {windowPos.x + 10.0f, windowPos.y + 7.0f}, {windowPos.x + 34.0f, windowPos.y + 31.0f});

            ImGui::SetCursorScreenPos({windowPos.x + 40.0f, windowPos.y});
            const float dragWidth = std::max(0.0f, windowSize.x - 40.0f - 3.0f * 34.0f - 10.0f);
            ImGui::InvisibleButton("##time_sales_drag", {dragWidth, kTitleBarHeight});
            if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
                ImGui::SetWindowPos({windowPos.x + io.MouseDelta.x, windowPos.y + io.MouseDelta.y});

            ImGui::SameLine(0.0f, 0.0f);
            if (titleButton("##minimize", 0)) {
                m_minimized = !m_minimized;
                if (!m_minimized && !m_maximized) m_restoreNormalRect = true;
            }
            ImGui::SameLine(0.0f, 0.0f);
            if (titleButton("##maximize", 1)) {
                m_maximized = !m_maximized;
                m_minimized = false;
                if (!m_maximized) m_restoreNormalRect = true;
            }
            ImGui::SameLine(0.0f, 0.0f);
            if (titleButton("##close", 2, IM_COL32(244, 118, 121, 255))) open = false;
        }

        if (embedded || !m_minimized) {
            if (!embedded)
                draw->AddLine({windowPos.x, windowPos.y + kTitleBarHeight},
                              {windowPos.x + windowSize.x, windowPos.y + kTitleBarHeight},
                              IM_COL32(55, 61, 72, 255), 1.0f);
            ImGui::SetCursorScreenPos({windowPos.x + 10.0f, windowPos.y + (embedded ? 8.0f : kTitleBarHeight + 7.0f)});
            ImGui::TextColored({0.65f, 0.70f, 0.78f, 1.0f}, "%s  |  %s",
                chart.config().symbol.c_str(), chart.config().timeframe.toString().c_str());
            ImGui::TextDisabled("Side estimated from quotes / tick rule; not broker-confirmed");
            ImGui::Separator();

            m_snapshot = chart.recentTrades(kVisibleTrades);
            double maxQuantity = 0.0;
            for (const Tick& tick : m_snapshot) maxQuantity = std::max(maxQuantity, tick.quantity);
            const double denominator = std::log1p(std::max(maxQuantity, 1e-12));

            if (ImGui::BeginTable("##time_sales_rows", 4,
                    ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp)) {
                ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthStretch, 1.35f);
                ImGui::TableSetupColumn("Price", ImGuiTableColumnFlags_WidthStretch, 1.0f);
                ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthStretch, 0.9f);
                ImGui::TableSetupColumn("Side", ImGuiTableColumnFlags_WidthStretch, 0.8f);
                ImGui::TableHeadersRow();
                for (auto it = m_snapshot.rbegin(); it != m_snapshot.rend(); ++it) {
                    const Tick& tick = *it;
                    float strength = denominator > 0.0
                        ? static_cast<float>(std::log1p(std::max(0.0, tick.quantity)) / denominator) : 0.0f;
                    strength = std::clamp(strength, 0.0f, 1.0f);
                    const int alpha = static_cast<int>(55.0f + strength * 165.0f);
                    ImU32 rowColor = IM_COL32(111, 121, 137, 55);
                    const char* side = "—";
                    ImU32 textColor = IM_COL32(192, 199, 211, 255);
                    if (tick.side == TradeSide::Buy) {
                        rowColor = IM_COL32(35, 171, 110, alpha); side = "BUY";
                        textColor = IM_COL32(140, 255, 194, 255);
                    } else if (tick.side == TradeSide::Sell) {
                        rowColor = IM_COL32(204, 55, 65, alpha); side = "SELL";
                        textColor = IM_COL32(255, 160, 164, 255);
                    }
                    ImGui::TableNextRow();
                    ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, rowColor);
                    const std::string time = formatTime(tick.timestamp, timezoneOffsetMinutes);
                    char price[48], size[48];
                    std::snprintf(price, sizeof(price), "%.6g", tick.price);
                    std::snprintf(size, sizeof(size), "%.4g", tick.quantity);
                    ImGui::TableNextColumn(); ImGui::TextUnformatted(time.c_str());
                    ImGui::TableNextColumn(); ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(textColor), "%s", price);
                    ImGui::TableNextColumn(); ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(textColor), "%s", size);
                    ImGui::TableNextColumn(); ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(textColor), "%s", side);
                }
                ImGui::EndTable();
            }
            if (m_snapshot.empty()) ImGui::TextDisabled("Waiting for live trades");
        }
        if (!embedded && !m_maximized && !m_minimized) {
            const ImVec2 pos = ImGui::GetWindowPos();
            const ImVec2 size = ImGui::GetWindowSize();
            m_normalX = pos.x; m_normalY = pos.y;
            m_normalW = size.x; m_normalH = size.y;
        }
    }
    ImGui::End();
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(2);
}

} // namespace vc
