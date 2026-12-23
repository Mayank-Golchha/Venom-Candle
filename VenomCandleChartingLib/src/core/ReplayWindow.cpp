#include "core/ReplayWindow.h"

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <exception>
#include <iterator>

#include "charts/ChartLayout.h"
#include "core/UserPaths.h"
#include "graphics/FrameRenderer.h"
#include "graphics/Swapchain.h"
#include "graphics/VulkanContext.h"
#include "indicators/builtin/overlay/BollingerBands.h"
#include "indicators/builtin/overlay/EMA.h"
#include "indicators/builtin/overlay/GexHeatmap.h"
#include "indicators/builtin/overlay/OiWalls.h"
#include "indicators/builtin/overlay/OiProfile.h"
#include "indicators/builtin/overlay/LiquidityHeatmap.h"
#include "indicators/builtin/overlay/SMA.h"
#include "indicators/builtin/overlay/VWAP.h"
#include "indicators/builtin/overlay/OURegime.h"
#include "indicators/builtin/overlay/OrderFlowImbalance.h"
#include "indicators/builtin/overlay/StackedImbalance.h"
#include "indicators/builtin/overlay/InstitutionalLevels.h"
#include "indicators/builtin/pane/MACD.h"
#include "indicators/builtin/pane/RSI.h"
#include "indicators/builtin/pane/VolumePane.h"
#include "indicators/builtin/pane/VolumeDelta.h"
#include "indicators/builtin/pane/SplitCVD.h"
#include "platform/Window.h"
#include "ui/InputState.h"
#include "ui/Watermark.h"
#include "utils/Log.h"
#include "utils/TimeUtils.h"

namespace vc {
namespace {
enum class ReplayControlIcon { Next, Play, Pause };

bool drawReplayButton(const char* id, ReplayControlIcon icon, const char* tooltip)
{
    constexpr ImVec2 buttonSize{34.0f, 32.0f};
    const ImVec2 position = ImGui::GetCursorScreenPos();
    ImGui::PushID(id);
    const bool clicked = ImGui::InvisibleButton("##button", buttonSize);
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImU32 fill = hovered ? IM_COL32(59, 61, 67, 255) : IM_COL32(42, 43, 48, 255);
    draw->AddRectFilled(position, {position.x + buttonSize.x, position.y + buttonSize.y}, fill, 6.0f);
    const ImU32 ink = IM_COL32(218, 220, 226, 255);
    const float cx = position.x + buttonSize.x * 0.5f;
    const float cy = position.y + buttonSize.y * 0.5f;
    if (icon == ReplayControlIcon::Play) {
        draw->AddTriangleFilled({cx - 4.0f, cy - 7.0f}, {cx - 4.0f, cy + 7.0f},
                                {cx + 7.0f, cy}, ink);
    } else if (icon == ReplayControlIcon::Pause) {
        draw->AddRectFilled({cx - 6.0f, cy - 7.0f}, {cx - 2.0f, cy + 7.0f}, ink, 1.0f);
        draw->AddRectFilled({cx + 2.0f, cy - 7.0f}, {cx + 6.0f, cy + 7.0f}, ink, 1.0f);
    } else {
        draw->AddTriangleFilled({cx - 5.0f, cy - 7.0f}, {cx - 5.0f, cy + 7.0f},
                                {cx + 3.0f, cy}, ink);
        draw->AddLine({cx + 7.0f, cy - 7.0f}, {cx + 7.0f, cy + 7.0f}, ink, 2.0f);
    }
    if (hovered) ImGui::SetTooltip("%s", tooltip);
    ImGui::PopID();
    return clicked;
}

bool drawReplaySpeedButton(const char* label)
{
    constexpr ImVec2 buttonSize{66.0f, 32.0f};
    const ImVec2 position = ImGui::GetCursorScreenPos();
    ImGui::PushID("replay_speed");
    const bool clicked = ImGui::InvisibleButton("##button", buttonSize);
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(position, {position.x + buttonSize.x, position.y + buttonSize.y},
                        hovered ? IM_COL32(59, 61, 67, 255) : IM_COL32(42, 43, 48, 255), 6.0f);
    const ImU32 ink = IM_COL32(205, 208, 215, 255);
    const ImVec2 center{position.x + 13.0f, position.y + 16.0f};
    draw->PathArcTo(center, 7.0f, 3.35f, 6.08f, 16);
    draw->PathStroke(ink, 0, 1.5f);
    draw->AddLine(center, {center.x + 4.0f, center.y - 4.0f}, ink, 1.6f);
    draw->AddCircleFilled(center, 1.4f, ink);
    draw->AddText({position.x + 25.0f, position.y + 9.0f}, ink, label);
    draw->AddLine({position.x + 54.0f, position.y + 14.0f},
                  {position.x + 57.0f, position.y + 17.0f}, ink, 1.5f);
    draw->AddLine({position.x + 57.0f, position.y + 17.0f},
                  {position.x + 60.0f, position.y + 14.0f}, ink, 1.5f);
    if (hovered) ImGui::SetTooltip("Playback speed");
    ImGui::PopID();
    return clicked;
}

IndicatorPane& pane(Chart& chart, std::string_view name)
{
    for (auto& item : chart.panes()) if (item.name() == name) return item;
    return chart.createPane(name);
}
}

ReplayWindow::ReplayWindow(AppConfig config, std::filesystem::path assetRoot,
                           ReplaySnapshot snapshot)
    : m_config(std::move(config))
    , m_assetRoot(std::move(assetRoot))
    , m_chart([&] {
        m_config.window.title = "VenomCandle Replay";
        m_config.chart.symbol = snapshot.instrument.symbol;
        m_config.chart.timeframe = snapshot.timeframe;
        return m_config.chart;
    }())
    , m_interaction(m_config.interaction)
{
    // The hidden-start setting belongs to the main chart's cold-start flow.
    // Replay is opened on demand and must remain visible when its window is
    // created, even when the parent application started hidden.
    m_config.window.startHidden = false;
    m_session.load(std::move(snapshot.history), snapshot.timeframe);
    m_chart.loadHistoricalMarketDepthChanges(m_session.sourceMarketDepth());
    m_chart.setHistoricalInstrument(snapshot.instrument);
    m_chart.addInstrument(snapshot.instrument);
    m_chart.setFootprintSettings(m_config.style.footprintMaxLevels,
        m_config.style.footprintMinLevelTicks, m_config.style.footprintMaxLevelTicks);
    m_chart.loadHistoricalCandles(m_session.visibleCandles());
    m_chart.loadHistoricalTicks(m_session.visibleTicks());
    m_chart.addOverlay<EMA>(20);
    m_chart.addOverlay<BollingerBands>(20, 2.0);
    m_chart.addOverlay<GexHeatmap>(userIndicatorDirectory(m_assetRoot) / "GEXHeatmap" / "settings.txt");
    m_chart.addOverlay<LiquidityHeatmap>();
    auto& volume = pane(m_chart, "Volume");
    volume.addIndicator<VolumePane>();
    volume.heightPixels = 100.0f;
    auto& rsi = pane(m_chart, "RSI");
    rsi.addIndicator<RSI>(14);
    rsi.heightPixels = 120.0f;
    auto& macd = pane(m_chart, "MACD");
    macd.addIndicator<MACD>(12, 26, 9);
    macd.heightPixels = 120.0f;
}

ReplayWindow::~ReplayWindow()
{
    if (m_frameRenderer) m_frameRenderer->activateUiContext();
    m_chartRenderer.shutdown();
    m_frameRenderer.reset();
    m_swapchain.reset();
    m_vulkan.reset();
    m_window.reset();
}

bool ReplayWindow::initialize()
{
    try {
        m_window = std::make_unique<Window>(m_config.window);
        m_window->setIcon(m_assetRoot / "assets" / "appImages" / "venom-candle-64.png");
        m_vulkan = std::make_unique<VulkanContext>(m_window->handle(), m_config.render.enableValidation);
        m_swapchain = std::make_unique<Swapchain>(*m_vulkan, m_window->handle(), m_config.window.vsync);
        m_frameRenderer = std::make_unique<FrameRenderer>(*m_vulkan, *m_swapchain, m_window->handle(),
            m_config.render, m_config.ui, m_assetRoot, false);
        m_chartRenderer.initialize(*m_vulkan, m_swapchain->format(), m_config.render,
                                   m_config.style, m_assetRoot / "shaders");
        auto& registry = m_chart.indicatorRegistry();
        registry.registerIndicator("SMA", IndicatorKind::Overlay,
            [](Chart& chart) { chart.addOverlay<SMA>(20); });
        registry.registerIndicator("EMA", IndicatorKind::Overlay,
            [](Chart& chart) { chart.addOverlay<EMA>(20); });
        registry.registerIndicator("Bollinger Bands", IndicatorKind::Overlay,
            [](Chart& chart) { chart.addOverlay<BollingerBands>(20, 2.0); });
        registry.registerIndicator("VWAP", IndicatorKind::Overlay,
            [](Chart& chart) { chart.addOverlay<VWAP>(); });
        registry.registerIndicator("OU Regime", IndicatorKind::Overlay,
            [](Chart& chart) { chart.addOverlay<OURegime>(); });
        const auto indicatorStateDirectory = userIndicatorDirectory(m_assetRoot);
        const auto gexSettingsPath = indicatorStateDirectory / "GEXHeatmap" / "settings.txt";
        registry.registerIndicator("GEX Heatmap", IndicatorKind::Overlay,
            [gexSettingsPath](Chart& chart) { chart.addOverlay<GexHeatmap>(gexSettingsPath); });
        const auto oiWallsSettingsPath = indicatorStateDirectory / "OIWalls" / "settings.txt";
        registry.registerIndicator("OI Walls", IndicatorKind::Overlay,
            [oiWallsSettingsPath](Chart& chart) { chart.addOverlay<OiWalls>(oiWallsSettingsPath); });
        const auto oiProfileSettingsPath = indicatorStateDirectory / "OIProfile" / "settings.txt";
        registry.registerIndicator("OI Profile", IndicatorKind::Overlay,
            [oiProfileSettingsPath](Chart& chart) { chart.addOverlay<OiProfile>(oiProfileSettingsPath); });
        registry.registerIndicator("Liquidity Heatmap", IndicatorKind::Overlay,
            [](Chart& chart) { chart.addOverlay<LiquidityHeatmap>(); });
        registry.registerIndicator("Volume", IndicatorKind::Pane,
            [](Chart& chart) { pane(chart, "Volume").addIndicator<VolumePane>(); });
        registry.registerIndicator("Volume Delta", IndicatorKind::Pane,
            [](Chart& chart) { pane(chart, "Volume Delta").addIndicator<VolumeDelta>(); });
        registry.registerIndicator("RSI", IndicatorKind::Pane,
            [](Chart& chart) { pane(chart, "RSI").addIndicator<RSI>(14); });
        registry.registerIndicator("MACD", IndicatorKind::Pane,
            [](Chart& chart) { pane(chart, "MACD").addIndicator<MACD>(12, 26, 9); });
        registry.registerIndicator("Order Flow Imbalance", IndicatorKind::Overlay,
            [](Chart& chart) { chart.addOverlay<OrderFlowImbalance>(); });
        registry.registerIndicator("Stacked Imbalance", IndicatorKind::Overlay,
            [](Chart& chart) { chart.addOverlay<StackedImbalance>(); });
        registry.registerIndicator("Institutional Levels", IndicatorKind::Overlay,
            [](Chart& chart) {
                auto& levels = chart.addOverlay<InstitutionalLevels>();
                if (const auto* engine = chart.marketDataEngine()) levels.setInstrumentTickSize(engine->tickSize());
            });
        registry.registerIndicator("Split CVD", IndicatorKind::Pane,
            [](Chart& chart) { pane(chart, "Split CVD").addIndicator<SplitCVD>(); });
        m_chart.updateIndicators();
        m_chart.commitIndicators();
        return true;
    } catch (const std::exception& e) {
        log::error("Replay window initialization failed: %s", e.what());
        return false;
    }
}

void ReplayWindow::handleEvent(const SDL_Event& event)
{
    if (m_frameRenderer) m_frameRenderer->activateUiContext();
    if (m_frameRenderer && SDL_GetWindowFromEvent(&event) == m_window->handle()) {
        ImGuiIO& io = ImGui::GetIO();
        switch (event.type) {
        case SDL_EVENT_MOUSE_MOTION:
            io.AddMousePosEvent(event.motion.x, event.motion.y);
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP: {
            int button = -1;
            if (event.button.button == SDL_BUTTON_LEFT) button = 0;
            else if (event.button.button == SDL_BUTTON_RIGHT) button = 1;
            else if (event.button.button == SDL_BUTTON_MIDDLE) button = 2;
            if (button >= 0) io.AddMouseButtonEvent(button, event.type == SDL_EVENT_MOUSE_BUTTON_DOWN);
            break;
        }
        case SDL_EVENT_MOUSE_WHEEL:
            // Match ImGui_ImplSDL3's convention used by the main chart: SDL's
            // horizontal wheel direction is inverted before ImGui receives it.
            io.AddMouseWheelEvent(-event.wheel.x, event.wheel.y);
            break;
        case SDL_EVENT_TEXT_INPUT:
            io.AddInputCharactersUTF8(event.text.text);
            break;
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP: {
            const SDL_Scancode scan = event.key.scancode;
            ImGuiKey key = ImGuiKey_None;
            if (scan >= SDL_SCANCODE_A && scan <= SDL_SCANCODE_Z)
                key = static_cast<ImGuiKey>(ImGuiKey_A + (scan - SDL_SCANCODE_A));
            else if (scan >= SDL_SCANCODE_1 && scan <= SDL_SCANCODE_9)
                key = static_cast<ImGuiKey>(ImGuiKey_1 + (scan - SDL_SCANCODE_1));
            else switch (scan) {
            case SDL_SCANCODE_TAB: key = ImGuiKey_Tab; break;
            case SDL_SCANCODE_LEFT: key = ImGuiKey_LeftArrow; break;
            case SDL_SCANCODE_RIGHT: key = ImGuiKey_RightArrow; break;
            case SDL_SCANCODE_UP: key = ImGuiKey_UpArrow; break;
            case SDL_SCANCODE_DOWN: key = ImGuiKey_DownArrow; break;
            case SDL_SCANCODE_PAGEUP: key = ImGuiKey_PageUp; break;
            case SDL_SCANCODE_PAGEDOWN: key = ImGuiKey_PageDown; break;
            case SDL_SCANCODE_HOME: key = ImGuiKey_Home; break;
            case SDL_SCANCODE_END: key = ImGuiKey_End; break;
            case SDL_SCANCODE_INSERT: key = ImGuiKey_Insert; break;
            case SDL_SCANCODE_DELETE: key = ImGuiKey_Delete; break;
            case SDL_SCANCODE_BACKSPACE: key = ImGuiKey_Backspace; break;
            case SDL_SCANCODE_SPACE: key = ImGuiKey_Space; break;
            case SDL_SCANCODE_RETURN: key = ImGuiKey_Enter; break;
            case SDL_SCANCODE_ESCAPE: key = ImGuiKey_Escape; break;
            default: break;
            }
            if (key != ImGuiKey_None)
                io.AddKeyEvent(key, event.type == SDL_EVENT_KEY_DOWN);
            const bool down = event.type == SDL_EVENT_KEY_DOWN;
            io.AddKeyEvent(ImGuiMod_Ctrl, down && (event.key.mod & SDL_KMOD_CTRL) != 0);
            io.AddKeyEvent(ImGuiMod_Shift, down && (event.key.mod & SDL_KMOD_SHIFT) != 0);
            io.AddKeyEvent(ImGuiMod_Alt, down && (event.key.mod & SDL_KMOD_ALT) != 0);
            io.AddKeyEvent(ImGuiMod_Super, down && (event.key.mod & SDL_KMOD_GUI) != 0);
            break;
        }
        case SDL_EVENT_WINDOW_FOCUS_GAINED: io.AddFocusEvent(true); break;
        case SDL_EVENT_WINDOW_FOCUS_LOST: io.AddFocusEvent(false); break;
        case SDL_EVENT_WINDOW_MOUSE_LEAVE: io.AddMousePosEvent(-FLT_MAX, -FLT_MAX); break;
        default: break;
        }
    }
    if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && m_window
        && event.window.windowID == SDL_GetWindowID(m_window->handle())) m_running = false;
}

void ReplayWindow::syncChart()
{
    if (m_renderedTimestamp == m_session.timestamp()) return;
    m_chart.setHistoricalMarketDepthTime(m_session.timestamp());
    m_chart.loadHistoricalCandles(m_session.visibleCandles());
    m_chart.loadHistoricalTicks(m_session.visibleTicks());
    m_renderedTimestamp = m_session.timestamp();
}

bool ReplayWindow::runFrame(double deltaSeconds)
{
    if (!m_running || !m_frameRenderer) return m_running;
    int width = 0, height = 0;
    m_window->pixelSize(width, height);
    if (width <= 0 || height <= 0 || m_window->minimized()) return m_running;
    if (static_cast<std::uint32_t>(width) != m_swapchain->extent().width
        || static_cast<std::uint32_t>(height) != m_swapchain->extent().height) recreateSwapchain();
    if (!m_swapchain || !m_swapchain->extent().width) return m_running;

    m_session.advance(std::chrono::duration<double>(deltaSeconds));
    syncChart();
    m_chart.updateScale();
    m_chart.updateIndicators();
    m_chart.commitIndicators();
    ChartLayout layout = computeChartLayout(width, height, m_config.style, m_chart.panes());
    m_chart.setPlotRect(layout.plot);

    if (!m_frameRenderer->beginFrame()) { recreateSwapchain(); return m_running; }
    m_frameRenderer->activateUiContext();
    ImGuiIO& io = ImGui::GetIO();
    int logicalWidth = 0, logicalHeight = 0;
    SDL_GetWindowSize(m_window->handle(), &logicalWidth, &logicalHeight);
    io.DeltaTime = static_cast<float>(std::max(deltaSeconds, 1.0 / 1000.0));
    io.DisplaySize = ImVec2(static_cast<float>(logicalWidth), static_cast<float>(logicalHeight));
    io.DisplayFramebufferScale = ImVec2(logicalWidth > 0 ? static_cast<float>(width) / logicalWidth : 1.0f,
                                        logicalHeight > 0 ? static_cast<float>(height) / logicalHeight : 1.0f);
    if (SDL_GetMouseFocus() == m_window->handle()) {
        float mouseX = 0.0f, mouseY = 0.0f;
        SDL_GetMouseState(&mouseX, &mouseY);
        io.AddMousePosEvent(mouseX, mouseY);
    } else {
        io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    }
    m_frameRenderer->beginUiFrame();
    const InputState input = InputState::capture();
    const bool leftPress = input.mouseClicked[0] || (input.mouseDown[0] && !m_leftMouseWasDown);
    m_leftMouseWasDown = input.mouseDown[0];
    bool selectedStart = false;
    if (m_selectingStart && leftPress && !input.wantsMouse && layout.plot.contains(input.mouseX, input.mouseY)) {
        const auto bars = m_session.sourceCandles();
        if (!bars.empty()) {
            const auto idx = static_cast<std::size_t>(std::clamp(std::llround(m_chart.viewport().indexAtX(input.mouseX)),
                0LL, static_cast<long long>(bars.size() - 1)));
            m_session.startAt(bars[idx].openTime);
            m_selectingStart = false;
            syncChart();
            selectedStart = true;
        }
    }
    if (!selectedStart) {
        m_tools.processInput(m_chart, layout, input);
        m_interaction.panPriceWithHeldWheel(m_chart, layout, input);
        if (!m_tools.blocksChartInteraction()) m_interaction.update(m_chart, layout, input);
    }

    m_frameRenderer->beginChartPass(m_config.style.background);
    m_chart.setTpoEnabled(m_config.style.tpoEnabled);
    m_chartRenderer.prepare(m_chart, layout);
    m_chartRenderer.record(m_frameRenderer->commandBuffer(), m_chart, layout, m_frameRenderer->frameIndex());
    m_chartRenderer.drawFootprint(m_chart, layout);
    ImDrawList* bg = ImGui::GetBackgroundDrawList();
    RenderStats stats;
    stats.totalCandles = m_chart.series().size();
    stats.fps = m_fps;
    stats.visibleCandles = static_cast<std::size_t>(layout.plot.w / std::max(m_chart.viewport().pixelsPerCandle(), 1e-9));
    stats.instances = m_chartRenderer.instanceCount();
    stats.lodLevel = m_chartRenderer.lodLevel();
    const OverlayAction overlayAction = m_overlay.draw(m_chart, layout, m_config, stats, {}, true);
    if (overlayAction.resetView) m_chart.resetView();
    m_indicatorRenderer.drawOverlays(bg, m_chart, layout);
    m_indicatorRenderer.drawPanes(bg, m_chart, layout, m_config.style);
    m_tools.draw(bg, m_chart, layout);
    if (m_selectingStart) {
        const float x = static_cast<float>(input.mouseX);
        if (input.mouseX >= layout.plot.x && input.mouseX <= layout.plot.right())
            bg->AddLine({x, static_cast<float>(layout.plot.y)}, {x, static_cast<float>(layout.plot.bottom())},
                        IM_COL32(245, 55, 65, 245), 2.0f);
    }
    const auto legend = m_legend.draw(m_chart, layout);
    for (auto idx : legend.removeOverlays) m_chart.removeOverlay(idx);
    for (const auto& [paneIndex, indicatorIndex] : legend.removePaneIndicators)
        m_chart.removePaneIndicator(paneIndex, indicatorIndex);
    m_toolBar.draw(layout, m_tools);
    bool unusedDOM = false, unusedTimeAndSales = false, unusedOptions = false, unusedStraddle = false;
    bool unusedVanna = false, unusedHeatmap = false, unusedFlow = false;
    unsigned nDOM = 0, nTime = 0, nOptions = 0, nStraddle = 0, nVanna = 0, nHeatmap = 0, nFlow = 0;
    const auto headerAction = m_header.draw(layout, m_chart.instruments(), m_chart.indicatorRegistry(),
        m_chart.activeInstrument(), m_chart.config().timeframe, m_config.style.footprintEnabled,
        m_config.style.clusterEnabled,
        m_config.style.tpoEnabled,
        false,
        unusedDOM, nDOM, unusedTimeAndSales, nTime, false, unusedOptions, nOptions,
        unusedStraddle, nStraddle, unusedVanna, nVanna, unusedHeatmap, nHeatmap,
        unusedFlow, nFlow, m_frameRenderer->logoTexture(), m_chart.marketLoading(), m_chart.marketError(),
        false, false, m_window ? m_window->handle() : nullptr, false);
    if (headerAction.closeWindowRequested) m_running = false;
    if (headerAction.footprintEnabled) {
        m_config.style.footprintEnabled = *headerAction.footprintEnabled;
    }
    if (headerAction.clusterEnabled) m_config.style.clusterEnabled = *headerAction.clusterEnabled;
    if (headerAction.tpoEnabled) m_config.style.tpoEnabled = *headerAction.tpoEnabled;
    if (headerAction.footprintEnabled || headerAction.clusterEnabled || headerAction.tpoEnabled) {
        m_chart.setFootprintSettings(m_config.style.footprintMaxLevels,
            m_config.style.footprintMinLevelTicks, m_config.style.footprintMaxLevelTicks);
        m_chartRenderer.updateStyle(m_config.style);
    }
    if (headerAction.indicatorName && !m_chart.addRegisteredIndicator(*headerAction.indicatorName))
        log::warn("Replay could not add indicator '%s'", headerAction.indicatorName->c_str());
    if (headerAction.timeframeChanged) {
        m_session.setTimeframe(headerAction.timeframe);
        m_chart.setTimeframe(headerAction.timeframe);
        m_chart.loadHistoricalCandles(m_session.visibleCandles());
        m_chart.loadHistoricalTicks(m_session.visibleTicks());
        m_renderedTimestamp = m_session.timestamp();
    }

    ImGui::SetNextWindowPos({static_cast<float>(width) * 0.5f,
        static_cast<float>(layout.header.y + layout.header.h + 8.0)}, ImGuiCond_FirstUseEver, {0.5f, 0.0f});
    ImGui::SetNextWindowSize({0.0f, 0.0f}, ImGuiCond_FirstUseEver);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {8.0f, 7.0f});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {5.0f, 4.0f});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 9.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(31, 32, 36, 250));
    ImGui::PushStyleColor(ImGuiCol_Border, IM_COL32(63, 65, 71, 255));
    ImGui::PushStyleColor(ImGuiCol_TitleBg, IM_COL32(31, 32, 36, 255));
    ImGui::PushStyleColor(ImGuiCol_TitleBgActive, IM_COL32(37, 38, 43, 255));
    ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(42, 43, 48, 255));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, IM_COL32(59, 61, 67, 255));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, IM_COL32(70, 72, 79, 255));
    if (ImGui::Begin("Replay", nullptr, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing)) {
        const auto source = m_session.sourceCandles();
        if (drawReplayButton("next", ReplayControlIcon::Next, "Next candle")) {
            if (m_selectingStart && !source.empty()) {
                m_session.startAt(source.front().openTime);
                m_selectingStart = false;
            }
            m_session.next();
            syncChart();
        }
        ImGui::SameLine();
        if (drawReplayButton("play_pause", m_session.playing() ? ReplayControlIcon::Pause : ReplayControlIcon::Play,
                             m_session.playing() ? "Pause replay" : "Play replay")) {
            if (m_session.playing()) {
                m_session.pause();
            } else {
                if (m_selectingStart && !source.empty())
                    m_session.startAt(source.front().openTime);
                m_selectingStart = false;
                m_session.play();
                syncChart();
            }
        }
        ImGui::SameLine();
        static constexpr double speeds[]{0.5, 1.0, 2.0, 5.0, 10.0, 20.0};
        static constexpr const char* labels[]{"0.5x", "1x", "2x", "5x", "10x", "20x"};
        int speed = 1;
        for (int i = 0; i < 6; ++i) if (std::abs(m_session.speed() - speeds[i]) < 0.01) speed = i;
        if (drawReplaySpeedButton(labels[speed])) ImGui::OpenPopup("##replay_speed_menu");
        if (ImGui::BeginPopup("##replay_speed_menu")) {
            for (int i = 0; i < 6; ++i) {
                if (ImGui::Selectable(labels[i], speed == i)) m_session.setSpeed(speeds[i]);
            }
            ImGui::EndPopup();
        }
    }
    ImGui::End();
    ImGui::PopStyleColor(7);
    ImGui::PopStyleVar(5);
    ui::drawWatermark(m_showWatermarkAbout,
        static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(m_frameRenderer->logoTexture())));
    m_frameRenderer->recordUi();
    if (m_frameRenderer->endFrame()) recreateSwapchain();
    m_fps = deltaSeconds > 0.0 ? 1.0 / deltaSeconds : 0.0;
    return m_running;
}

void ReplayWindow::recreateSwapchain()
{
    if (!m_window || !m_vulkan || !m_swapchain || !m_frameRenderer) return;
    int width = 0, height = 0;
    m_window->pixelSize(width, height);
    if (width <= 0 || height <= 0) return;
    vkDeviceWaitIdle(m_vulkan->device());
    const auto oldFormat = m_swapchain->format();
    if (m_swapchain->recreate()) {
        m_frameRenderer->onSwapchainRecreated();
        if (oldFormat != m_swapchain->format()) {
            m_chartRenderer.shutdown();
            m_chartRenderer.initialize(*m_vulkan, m_swapchain->format(), m_config.render,
                                       m_config.style, m_assetRoot / "shaders");
        }
    }
}

} // namespace vc
