#pragma once

#include <filesystem>
#include <memory>

#include "core/Config.h"
#include "data/ReplaySession.h"
#include "data/ReplaySnapshot.h"
#include "charts/Chart.h"
#include "renderers/ChartRenderer.h"
#include "renderers/IndicatorOverlayRenderer.h"
#include "ui/ChartHeaderBar.h"
#include "ui/ChartInteraction.h"
#include "ui/ChartOverlay.h"
#include "ui/ChartToolBar.h"
#include "ui/IndicatorLegend.h"
#include "tools/ToolManager.h"

union SDL_Event;

namespace vc {

class Window;
class VulkanContext;
class Swapchain;
class FrameRenderer;

// A secondary native window that owns one ordinary Chart, not another app loop.
class ReplayWindow {
public:
    ReplayWindow(AppConfig config, std::filesystem::path assetRoot,
                 ReplaySnapshot snapshot);
    ~ReplayWindow();
    ReplayWindow(const ReplayWindow&) = delete;
    ReplayWindow& operator=(const ReplayWindow&) = delete;

    bool initialize();
    bool runFrame(double deltaSeconds);
    void handleEvent(const SDL_Event& event);
    [[nodiscard]] bool running() const noexcept { return m_running; }
    [[nodiscard]] Window* window() const noexcept { return m_window.get(); }

private:
    void recreateSwapchain();
    void syncChart();

    AppConfig m_config;
    std::filesystem::path m_assetRoot;
    ReplaySession m_session;
    Chart m_chart;
    std::unique_ptr<Window> m_window;
    std::unique_ptr<VulkanContext> m_vulkan;
    std::unique_ptr<Swapchain> m_swapchain;
    std::unique_ptr<FrameRenderer> m_frameRenderer;
    ChartRenderer m_chartRenderer;
    IndicatorOverlayRenderer m_indicatorRenderer;
    ChartInteraction m_interaction;
    ChartOverlay m_overlay;
    IndicatorLegend m_legend;
    ChartHeaderBar m_header;
    ChartToolBar m_toolBar;
    tools::ToolManager m_tools;
    TimestampNs m_renderedTimestamp = 0;
    bool m_selectingStart = true;
    bool m_leftMouseWasDown = false;
    bool m_showWatermarkAbout = false;
    bool m_running = true;
    double m_fps = 0.0;
};

} // namespace vc
