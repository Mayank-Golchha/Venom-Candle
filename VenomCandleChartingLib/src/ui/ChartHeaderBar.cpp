#include "ui/ChartHeaderBar.h"

#include <SDL3/SDL.h>

#include <imgui.h>

#include <array>
#include <algorithm>
#include <cstdio>
#include <cstdint>
#include <cctype>
#include <filesystem>
#include "core/UserPaths.h"

namespace vc {
namespace {
struct TfEntry { const char* label; Timeframe value; };
const std::array<TfEntry, 9> kTimeframes{{
    {"1m", Timeframe::minutes(1)}, {"3m", Timeframe::minutes(3)},
    {"5m", Timeframe::minutes(5)}, {"15m", Timeframe::minutes(15)},
    {"30m", Timeframe::minutes(30)}, {"1h", Timeframe::hours(1)},
    {"4h", Timeframe::hours(4)}, {"1D", Timeframe::days(1)},
    {"1W", Timeframe::days(7)}
}};

bool sameSymbol(std::string_view a, std::string_view b)
{
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) return false;
    return true;
}

bool iconButton(const char* id, int kind, bool selected = false)
{
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::PushStyleColor(ImGuiCol_Button, selected ? ImVec4{0.12f, 0.18f, 0.25f, 1.0f}
                                                    : ImVec4{0.055f, 0.063f, 0.075f, 1.0f});
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4{0.13f, 0.15f, 0.18f, 1.0f});
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4{0.17f, 0.19f, 0.23f, 1.0f});
    const bool clicked = ImGui::Button(id, {32.0f, 28.0f});
    ImGui::PopStyleColor(3);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const bool hovered = ImGui::IsItemHovered();
    const ImU32 color = kind == 3
        ? (selected ? IM_COL32(86, 224, 196, 255) : hovered ? IM_COL32(160, 244, 224, 255) : IM_COL32(106, 194, 183, 255))
        : hovered ? IM_COL32(240, 243, 248, 255) : IM_COL32(185, 192, 204, 255);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", kind == 1 ? "Indicators" : kind == 3 ? "Trading Buddy" : "Chart style");
    if (kind == 0) { // candle style
        const float ox = origin.x + 2.0f, oy = origin.y;
        draw->AddRect({ox + 16.5f, oy + 10.5f}, {ox + 21.5f, oy + 18.5f}, color, 0.5f, 1.0f, 0);
        draw->AddRectFilled({ox + 17.0f, oy + 11.0f}, {ox + 20.0f, oy + 17.0f}, color);
        draw->AddLine({ox + 18.5f, oy + 7.0f}, {ox + 18.5f, oy + 10.5f}, color, 1.0f);
        draw->AddLine({ox + 18.5f, oy + 18.5f}, {ox + 18.5f, oy + 21.0f}, color, 1.0f);
        draw->AddRect({ox + 8.5f, oy + 7.5f}, {ox + 13.5f, oy + 20.5f}, color, 0.5f, 1.0f, 0);
        draw->AddRectFilled({ox + 9.0f, oy + 8.0f}, {ox + 12.0f, oy + 20.0f}, color);
        draw->AddLine({ox + 10.5f, oy + 4.0f}, {ox + 10.5f, oy + 7.5f}, color, 1.0f);
        draw->AddLine({ox + 10.5f, oy + 20.5f}, {ox + 10.5f, oy + 24.0f}, color, 1.0f);
    } else if (kind == 3) {
        const float ox = origin.x + 2.0f, oy = origin.y;
        const ImU32 glow = selected ? IM_COL32(43, 204, 172, 42) : IM_COL32(43, 204, 172, 24);
        draw->AddCircleFilled({ox + 15.0f, oy + 14.0f}, 11.0f, glow);
        draw->AddLine({ox + 15.0f, oy + 5.0f}, {ox + 15.0f, oy + 8.0f}, color, 1.5f);
        draw->AddCircleFilled({ox + 15.0f, oy + 4.5f}, 1.8f, color);
        draw->AddRectFilled({ox + 7.0f, oy + 8.0f}, {ox + 23.0f, oy + 21.0f}, IM_COL32(18, 30, 35, 255), 4.0f);
        draw->AddRect({ox + 7.0f, oy + 8.0f}, {ox + 23.0f, oy + 21.0f}, color, 4.0f, 0, 1.5f);
        draw->AddLine({ox + 5.0f, oy + 13.0f}, {ox + 7.0f, oy + 13.0f}, color, 1.5f);
        draw->AddLine({ox + 23.0f, oy + 13.0f}, {ox + 25.0f, oy + 13.0f}, color, 1.5f);
        draw->AddCircleFilled({ox + 11.5f, oy + 13.5f}, 1.35f, color);
        draw->AddCircleFilled({ox + 18.5f, oy + 13.5f}, 1.35f, color);
        draw->AddLine({ox + 12.0f, oy + 17.5f}, {ox + 18.0f, oy + 17.5f}, color, 1.35f);
    } else if (kind == 1) {
        const float ox = origin.x + 2.0f, oy = origin.y;
        draw->AddLine({ox + 11.0f, oy + 11.5f}, {ox + 18.0f, oy + 11.5f}, color, 1.0f);
        draw->AddLine({ox + 17.0f, oy + 17.0f}, {ox + 22.0f, oy + 22.0f}, color, 1.0f);
        draw->AddLine({ox + 22.0f, oy + 17.0f}, {ox + 17.0f, oy + 22.0f}, color, 1.0f);
        draw->AddBezierCubic({ox + 19.5f, oy + 8.0f}, {ox + 19.5f, oy + 4.7f},
                             {ox + 14.5f, oy + 4.7f}, {ox + 14.5f, oy + 8.0f}, color, 1.0f);
        draw->AddLine({ox + 14.5f, oy + 8.0f}, {ox + 14.5f, oy + 19.0f}, color, 1.0f);
        draw->AddBezierCubic({ox + 14.5f, oy + 19.0f}, {ox + 14.5f, oy + 22.3f},
                             {ox + 9.5f, oy + 22.3f}, {ox + 9.5f, oy + 19.0f}, color, 1.0f);
    } else { // pane layout
        for (int row = 0; row < 2; ++row)
            for (int col = 0; col < 2; ++col) {
                const ImVec2 a{origin.x + 5.0f + col * 9.0f, origin.y + 5.0f + row * 9.0f};
                draw->AddRect(a, {a.x + 7.0f, a.y + 7.0f}, color, 1.5f, 0, 1.2f);
            }
    }
    return clicked;
}

bool windowControlButton(const char* id, const char* tooltip, int icon, bool active = false)
{
    const bool clicked = ImGui::InvisibleButton(id, {30.0f, 28.0f});
    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 max = ImGui::GetItemRectMax();
    const bool hovered = ImGui::IsItemHovered();
    if (hovered) ImGui::SetTooltip("%s", tooltip);
    const float cx = (min.x + max.x) * 0.5f;
    const float cy = (min.y + max.y) * 0.5f;
    const ImU32 color = hovered ? IM_COL32(255, 255, 255, 255) : IM_COL32(220, 224, 231, 255);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (icon == 0) {
        draw->AddLine({cx - 6.0f, cy + 2.0f}, {cx + 6.0f, cy + 2.0f}, color, 1.2f);
    } else if (icon == 1 && active) {
        draw->AddRect({cx - 3.0f, cy - 5.0f}, {cx + 5.0f, cy + 3.0f}, color, 0.0f, 1.0f, 0);
        draw->AddRect({cx - 5.0f, cy - 3.0f}, {cx + 3.0f, cy + 5.0f}, color, 0.0f, 1.0f, 0);
    } else if (icon == 1) {
        draw->AddRect({cx - 5.0f, cy - 5.0f}, {cx + 5.0f, cy + 5.0f}, color, 0.0f, 1.0f, 0);
    } else {
        draw->AddLine({cx - 5.0f, cy - 5.0f}, {cx + 5.0f, cy + 5.0f}, color, 1.2f);
        draw->AddLine({cx + 5.0f, cy - 5.0f}, {cx - 5.0f, cy + 5.0f}, color, 1.2f);
    }
    return clicked;
}
}

void ChartHeaderBar::setActiveSymbol(std::string_view symbol)
{
    const std::size_t count = std::min(symbol.size(), m_search.size() - 1);
    std::copy_n(symbol.data(), count, m_search.data());
    m_search[count] = '\0';
    m_showResults = false;
}

ChartHeaderAction ChartHeaderBar::draw(const ChartLayout& layout,
                                        const InstrumentCatalog& catalog,
                                        const IndicatorRegistry& indicators,
                                        const Instrument& active,
                                        const Timeframe& timeframe,
                                        bool footprintEnabled,
                                        bool clusterEnabled,
                                        bool tpoEnabled,
                                        bool tradingBuddyOpen,
                                        bool& showDOM,
                                        unsigned& newDOMWindows,
                                        bool& showTimeAndSales,
                                        unsigned& newTimeAndSalesWindows,
                                        bool supportsOptions,
                                        bool& showOptionsChain,
                                        unsigned& newOptionsChainWindows,
                                        bool& showStraddleChart,
                                        unsigned& newStraddleChartWindows,
                                        bool& showVannaCharm,
                                        unsigned& newVannaCharmWindows,
                                        bool& showOptionHeatmap,
                                        unsigned& newOptionHeatmapWindows,
                                        bool& showOptionsFlow,
                                        unsigned& newOptionsFlowWindows,
                                        VkDescriptorSet logo,
                                        bool loading,
                                        std::string_view error,
                                        bool showTools,
                                        bool showReplay,
                                        SDL_Window* nativeWindow,
                                        bool showLayout)
{
    ChartHeaderAction action;
    const ImVec2 pos{static_cast<float>(layout.header.x), static_cast<float>(layout.header.y)};
    const ImVec2 size{static_cast<float>(layout.header.w), static_cast<float>(layout.header.h)};
    ImGui::SetNextWindowPos(pos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {10.0f, 5.0f});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {8.0f, 4.0f});
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4{0.055f, 0.063f, 0.075f, 1.0f});
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4{0.18f, 0.20f, 0.23f, 1.0f});
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{0.055f, 0.063f, 0.075f, 1.0f});
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4{0.13f, 0.15f, 0.18f, 1.0f});
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4{0.17f, 0.19f, 0.23f, 1.0f});
    if (ImGui::Begin("##chart_header", nullptr, flags)) {
        ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.12f);
        ImGui::SetCursorPosY((size.y - 28.0f) * 0.5f);
        ImGui::Image(static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(logo)), {28.0f, 28.0f});
        ImGui::SameLine(0.0f, 2.0f);
        ImGui::SetNextItemWidth(205.0f);
        const std::string current = active.symbol.empty() ? "" : active.symbol;
        if (m_search[0] == '\0' && !current.empty())
            std::snprintf(m_search.data(), m_search.size(), "%s", current.c_str());
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 5.0f);
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4{0.09f, 0.105f, 0.13f, 1.0f});
        if (m_focusSearch) { ImGui::SetKeyboardFocusHere(); m_focusSearch = false; }
        const bool searchSubmitted = ImGui::InputTextWithHint("##instrument_search", "Search stocks",
            m_search.data(), m_search.size(), ImGuiInputTextFlags_EnterReturnsTrue);
        const ImVec2 searchMin = ImGui::GetItemRectMin();
        const ImVec2 searchMax = ImGui::GetItemRectMax();
        const bool searchClicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
        const bool searchActive = ImGui::IsItemActive();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
        if (searchClicked || searchActive) m_showResults = true;
        bool resultsHovered = false;
        if (m_showResults) {
            ImGui::SetNextWindowPos({searchMin.x, searchMax.y + 5.0f}, ImGuiCond_Always);
            ImGui::SetNextWindowSize({360.0f, 258.0f}, ImGuiCond_Always);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {8.0f, 8.0f});
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {4.0f, 4.0f});
            ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 7.0f);
            ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4{0.075f, 0.085f, 0.105f, 0.99f});
            ImGui::PushStyleColor(ImGuiCol_Border, ImVec4{0.22f, 0.25f, 0.30f, 1.0f});
            constexpr ImGuiWindowFlags resultFlags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                ImGuiWindowFlags_NoNavFocus | ImGuiWindowFlags_NoScrollbar;
            if (ImGui::Begin("##instrument_results", nullptr, resultFlags)) {
                ImGui::TextDisabled("INSTRUMENTS");
                ImGui::Separator();
                const auto matches = catalog.search(m_search.data(), 30);
                if (matches.empty()) ImGui::TextDisabled("No matching instruments");
                if (searchSubmitted) {
                    auto exact = std::find_if(matches.begin(), matches.end(), [&](const Instrument* item) {
                        return sameSymbol(item->symbol, m_search.data()) ||
                            (sameSymbol(m_search.data(), "BANKNIFTY") &&
                                (sameSymbol(item->symbol, "NIFTY BANK") || sameSymbol(item->name, "NIFTY BANK")));
                    });
                    if (!matches.empty() && matches.front()->isIndex &&
                        (sameSymbol(m_search.data(), "NIFTY") || sameSymbol(m_search.data(), "SENSEX")))
                        exact = matches.begin();
                    if (exact != matches.end()) {
                        action.instrument = **exact;
                        std::snprintf(m_search.data(), m_search.size(), "%s", (*exact)->symbol.c_str());
                        m_showResults = false;
                    }
                }
                for (std::size_t i = 0; i < matches.size(); ++i) {
                    const Instrument* item = matches[i];
                    ImGui::PushID(static_cast<int>(i));
                    const bool rowActivated = ImGui::Selectable("##instrument_result", false, 0, {0.0f, 42.0f});
                    const bool rowClicked = ImGui::IsItemClicked(ImGuiMouseButton_Left)
                        || (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && ImGui::IsItemHovered());
                    if (rowActivated || rowClicked) {
                        action.instrument = *item;
                        std::snprintf(m_search.data(), m_search.size(), "%s", item->symbol.c_str());
                        m_showResults = false;
                    }
                    const ImVec2 rowMin = ImGui::GetItemRectMin();
                    const ImU32 symbolColor = IM_COL32(228, 233, 243, 255);
                    const ImU32 detailColor = IM_COL32(147, 158, 176, 255);
                    ImDrawList* rowDraw = ImGui::GetWindowDrawList();
                    rowDraw->AddText({rowMin.x + 10.0f, rowMin.y + 3.0f}, symbolColor, item->symbol.c_str());
                    const std::string detail = item->name + "  |  " + item->exchange;
                    rowDraw->AddText({rowMin.x + 10.0f, rowMin.y + 21.0f}, detailColor, detail.c_str());
                    ImGui::PopID();
                }
            }
            resultsHovered = ImGui::IsWindowHovered();
            ImGui::End();
            ImGui::PopStyleColor(2);
            ImGui::PopStyleVar(3);
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !resultsHovered && !searchClicked)
                m_showResults = false;
        }
        ImGui::SameLine();
        if (ImGui::Button("+")) {
            m_focusSearch = true;
            m_showResults = true;
        }
        ImGui::SameLine(0.0f, 15.0f);
        const char* activeTf = "1m";
        for (const auto& entry : kTimeframes) if (entry.value == timeframe) { activeTf = entry.label; break; }
        if (ImGui::Button(activeTf)) ImGui::OpenPopup("##timeframes");
        ImGui::SameLine(0.0f, -6.0f);
        if (ImGui::ArrowButton("##tf_arrow", ImGuiDir_Down)) ImGui::OpenPopup("##timeframes");
        if (ImGui::BeginPopup("##timeframes")) {
            for (const auto& entry : kTimeframes) {
                if (ImGui::Selectable(entry.label, timeframe == entry.value)) {
                    action.timeframeChanged = timeframe != entry.value;
                    action.timeframe = entry.value;
                    ImGui::CloseCurrentPopup();
                }
            }
            ImGui::Separator();
            ImGui::TextDisabled("Custom timeframes are available through the chart API");
            ImGui::EndPopup();
        }
        ImGui::SameLine(0.0f, 14.0f);
        if (iconButton("##chart_style", 0, footprintEnabled || clusterEnabled || tpoEnabled)) ImGui::OpenPopup("##chart_types");
        const ImVec2 chartStyleButton = ImGui::GetItemRectMin();
        ImGui::SetNextWindowPos({chartStyleButton.x, ImGui::GetWindowPos().y + ImGui::GetWindowSize().y}, ImGuiCond_Appearing);
        if (ImGui::BeginPopup("##chart_types")) {
            if (ImGui::MenuItem("Candles", nullptr, !footprintEnabled && !clusterEnabled && !tpoEnabled)) {
                action.footprintEnabled = false; action.clusterEnabled = false; action.tpoEnabled = false;
            }
            if (ImGui::MenuItem("Footprint", nullptr, footprintEnabled)) {
                action.footprintEnabled = true;
                action.clusterEnabled = false;
                action.tpoEnabled = false;
            }
            if (ImGui::MenuItem("Cluster chart", nullptr, clusterEnabled)) {
                action.footprintEnabled = false;
                action.clusterEnabled = true;
                action.tpoEnabled = false;
            }
            if (ImGui::MenuItem("TPO candles", nullptr, tpoEnabled)) {
                action.footprintEnabled = false;
                action.clusterEnabled = false;
                action.tpoEnabled = true;
            }
            ImGui::EndPopup();
        }
        ImGui::SameLine();
        const bool indicatorClicked = iconButton("##indicators", 1);
        if (indicatorClicked) ImGui::OpenPopup("##indicator_menu");
        const ImVec2 indicatorButton = ImGui::GetItemRectMin();
        ImGui::SetNextWindowPos({indicatorButton.x, ImGui::GetWindowPos().y + ImGui::GetWindowSize().y}, ImGuiCond_Appearing);
        if (ImGui::BeginPopup("##indicator_menu")) {
            ImGui::TextDisabled("INDICATORS");
            ImGui::Separator();
            if (ImGui::BeginMenu("Indicator templates")) {
                ImGui::SetNextItemWidth(190);
                ImGui::InputTextWithHint("##template-name", "Template name", m_templateName.data(), m_templateName.size());
                const std::string name(m_templateName.data());
                if (ImGui::MenuItem("Save current setup", nullptr, false, validIndicatorTemplateName(name)))
                    action.saveIndicatorTemplate = name;
                if (ImGui::BeginMenu("Load template")) {
                    std::error_code ec;
                    const auto dir = indicatorTemplateDirectory();
                    if (std::filesystem::is_directory(dir, ec)) {
                        for (const auto& file : std::filesystem::directory_iterator(dir, ec)) {
                            if (file.path().extension() != ".vct") continue;
                            const auto stem = file.path().stem().string();
                            if (validIndicatorTemplateName(stem) && ImGui::MenuItem(stem.c_str())) action.loadIndicatorTemplate = stem;
                        }
                    }
                    ImGui::EndMenu();
                }
                bool restore = indicatorAutoRestoreEnabled();
                if (ImGui::MenuItem("Restore last setup on startup", nullptr, &restore)) action.indicatorAutoRestore = restore;
                ImGui::EndMenu();
            }
            ImGui::Separator();
            if (indicators.all().empty()) ImGui::TextDisabled("No indicators registered");
            for (const auto& indicator : indicators.all()) {
                const char* kind = indicator.kind == IndicatorKind::Overlay ? "Overlay" :
                                   indicator.kind == IndicatorKind::Pane ? "Pane" : "Annotation";
                if (ImGui::MenuItem(indicator.name.c_str(), kind))
                    action.indicatorName = indicator.name;
            }
            ImGui::EndPopup();
        }
        ImGui::SameLine(0.0f, 8.0f);
        if (ImGui::Button("Pine Editor")) action.openPineEditor = true;
        if (showLayout) {
            ImGui::SameLine(0.0f, 2.0f);
            action.layoutPreset = m_layoutPicker.draw();
            ImGui::SameLine(0.0f, 7.0f);
        }
        bool restoreChartRequested = false;
        if (showTools) {
            m_toolsMenu.draw(showDOM, newDOMWindows, showTimeAndSales, newTimeAndSalesWindows,
                             supportsOptions, showOptionsChain, newOptionsChainWindows,
                             showStraddleChart, newStraddleChartWindows,
                             showVannaCharm, newVannaCharmWindows,
                             showOptionHeatmap, newOptionHeatmapWindows,
                             showOptionsFlow, newOptionsFlowWindows,
                             restoreChartRequested);
        }
        action.restoreChart = restoreChartRequested;
        if (showReplay) {
            ImGui::SameLine(0.0f, 8.0f);
            action.replayRequested = ImGui::Button("Replay");
        }
        if (loading || !error.empty()) {
            ImGui::SameLine();
            if (loading) ImGui::TextDisabled("Loading %s...", active.symbol.c_str());
            else ImGui::TextColored({0.95f, 0.42f, 0.38f, 1.0f}, "%.*s",
                                    static_cast<int>(error.size()), error.data());
        }
        const float rightX = ImGui::GetWindowWidth() - 294.0f;
        ImGui::SameLine(rightX);
        if (iconButton("##trading_buddy", 3, tradingBuddyOpen)) action.toggleTradingBuddy = true;
        ImGui::SameLine();
        ImGui::BeginDisabled();
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{0.88f, 0.18f, 0.24f, 1.0f});
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4{0.95f, 0.25f, 0.30f, 1.0f});
        ImGui::Button("Sell", {62.0f, 28.0f});
        ImGui::PopStyleColor(2);
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{0.12f, 0.34f, 0.92f, 1.0f});
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4{0.20f, 0.44f, 1.0f, 1.0f});
        ImGui::Button("Buy", {62.0f, 28.0f});
        ImGui::PopStyleColor(2);
        ImGui::EndDisabled();
        if (nativeWindow) {
            ImGui::SameLine(0.0f, 14.0f);
            if (windowControlButton("##minimize", "Minimize", 0)) SDL_MinimizeWindow(nativeWindow);
            ImGui::SameLine(0.0f, 3.0f);
            const bool maximized = (SDL_GetWindowFlags(nativeWindow) & SDL_WINDOW_MAXIMIZED) != 0;
            if (windowControlButton("##maximize", maximized ? "Restore" : "Maximize", 1, maximized)) {
                if (maximized) SDL_RestoreWindow(nativeWindow);
                else SDL_MaximizeWindow(nativeWindow);
            }
            ImGui::SameLine(0.0f, 3.0f);
            if (windowControlButton("##close", "Close", 2)) action.closeWindowRequested = true;
        }
        ImGui::PopFont();
    }
    ImGui::End();
    ImGui::PopStyleColor(5);
    ImGui::PopStyleVar(2);
    return action;
}

} // namespace vc
