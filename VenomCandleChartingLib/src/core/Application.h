#pragma once

#include <filesystem>
#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "charts/ChartManager.h"
#include "core/Config.h"
#include "core/EarningsAnnouncementMonitor.h"
#include "data/SyntheticFeed.h"
#include "data/Instrument.h"
#include "data/MarketDataSource.h"
#include "data/DemoMarketDataSource.h"
#include "data/DemoOptionChainBroker.h"
#include "data/ReplaySnapshot.h"
#include "core/ReplayWindow.h"
#include "renderers/ChartRenderer.h"
#include "renderers/IndicatorOverlayRenderer.h"
#include "renderers/OptionsGraphRenderer.h"
#include "ui/ChartInteraction.h"
#include "ui/ChartOverlay.h"
#include "ui/ChartToolBar.h"
#include "ui/IndicatorLegend.h"
#include "ui/SettingsPanel.h"
#include "ui/TimeframeToolbar.h"
#include "ui/ChartHeaderBar.h"
#include "ui/TradingBuddy.h"
#include "ui/tools/TimeAndSalesWindow.h"
#include "ui/tools/DOMWindow.h"
#include "ui/tools/OptionsChainWindow.h"
#include "ui/tools/StraddleStrangleChartWindow.h"
#include "ui/tools/VannaCharmExposureWindow.h"
#include "ui/tools/OptionHeatmapWindow.h"
#include "ui/tools/OptionsFlowWindow.h"
#include "tools/ToolManager.h"
#include "layout/LayoutManager.h"
#include "pine/ast.hpp"

union SDL_Event;

namespace vc {

class Window;
class VulkanContext;
class Swapchain;
class FrameRenderer;
class DesktopHostBridge;

struct ReplayControlCallbacks {
    std::function<bool()> isPlaying;
    std::function<void(bool)> setPlaying;
    std::function<double()> speed;
    std::function<void(double)> setSpeed;
    std::function<std::size_t()> position;
    std::function<std::size_t()> tickCount;
};

// Owns the application lifetime: window, Vulkan objects, chart instances and
// the frame loop. Data processing and rendering stay decoupled: ticks are
// queued and drained once per frame before anything is rendered.
class Application {
public:
    Application(AppConfig config, std::filesystem::path assetRoot);
    ~Application();

    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;

    bool initialize();
    int run();
    void setEngineHostMode(bool enabled) noexcept { m_engineHostMode = enabled; }
    // Configure before initialize(), or update the visible chart after startup.
    void setMarketDataSource(MarketDataSource* source);
    // Optional file-replay controls. Live broker applications leave this unset.
    void setReplayControls(ReplayControlCallbacks controls) { m_replayControls = std::move(controls); }
    void setInitialInstrument(Instrument instrument);
    void addInstruments(std::vector<Instrument> instruments);
    bool registerIndicator(std::string name, IndicatorKind kind,
                           std::function<void(Chart&)> addToChart);
    [[nodiscard]] LayoutManager& layoutManager() noexcept { return m_layoutManager; }
    [[nodiscard]] const LayoutManager& layoutManager() const noexcept { return m_layoutManager; }
    [[nodiscard]] ChartManager& chartManager() noexcept { return m_charts; }

private:
    void handleEvents();
    void handleEvent(const SDL_Event& event);
    bool runFrame(double deltaSeconds);
    void recreateSwapchain();
    void updateFps(double frameSeconds);
    void ensurePriceChartRenderer(Chart& chart);
    void processHostCommands();

    struct FloatingTimeAndSales {
        FloatingTimeAndSales(std::uint64_t id, Chart* target) : window(id), chart(target) {}
        TimeAndSalesWindow window;
        Chart* chart = nullptr;
        bool open = true;
    };
    struct FloatingDOM {
        FloatingDOM(std::uint64_t id, Chart* target) : window(id), chart(target) {}
        DOMWindow window;
        Chart* chart = nullptr;
        bool open = true;
    };
    struct FloatingOptionsChain {
        FloatingOptionsChain(std::uint64_t id, Chart* target) : window(id), chart(target) {}
        OptionsChainWindow window;
        Chart* chart = nullptr;
        bool open = true;
    };
    struct FloatingStraddleChart {
        FloatingStraddleChart(std::uint64_t id, Chart* target) : window(id), chart(target) {}
        StraddleStrangleChartWindow window;
        Chart* chart = nullptr;
        bool open = true;
    };
    struct FloatingVannaCharm {
        FloatingVannaCharm(std::uint64_t id, Chart* target) : window(id), chart(target) {}
        VannaCharmExposureWindow window;
        Chart* chart = nullptr;
        bool open = true;
    };
    struct FloatingOptionHeatmap {
        FloatingOptionHeatmap(std::uint64_t id, Chart* target) : window(id), chart(target) {}
        OptionHeatmapWindow window;
        Chart* chart = nullptr;
        bool open = true;
    };
    struct FloatingOptionsFlow {
        FloatingOptionsFlow(std::uint64_t id, Chart* target) : window(id), chart(target) {}
        OptionsFlowWindow window;
        Chart* chart = nullptr;
        bool open = true;
    };

    AppConfig m_config;
    std::optional<Instrument> m_initialInstrument;
    std::filesystem::path m_assetRoot;
    std::filesystem::path m_configPath;  // stored for saveConfig()

    std::unique_ptr<Window> m_window;
    std::unique_ptr<VulkanContext> m_vulkan;
    std::unique_ptr<Swapchain> m_swapchain;
    std::unique_ptr<FrameRenderer> m_frameRenderer;

    std::unordered_map<Chart*, std::unique_ptr<ChartRenderer>> m_chartRenderers;
    IndicatorOverlayRenderer m_indicatorRenderer;
    OptionsGraphRenderer m_optionsGraphRenderer;
    // Declared before ChartManager so the source outlives its charts.
    std::unique_ptr<DemoMarketDataSource> m_builtinMarketSource;
    DemoOptionChainBroker m_demoOptionChainBroker;
    bool m_usingBuiltinMarketSource = false;
    ChartManager m_charts;
    Chart* m_chart = nullptr;
    Chart* m_activeChart = nullptr;
    std::string m_selectedPanelId = "main";
    std::string m_lastChartId = "main";
    bool m_leftMouseWasDown = false;
    bool m_showWatermarkAbout = false;
    LayoutManager m_layoutManager;
    ChartInteraction m_interaction;
    tools::ToolManager m_toolManager;
    ChartOverlay m_overlay;
    IndicatorLegend m_indicatorLegend;
    ChartToolBar m_chartToolBar;
    TimeframeToolbar m_tfToolbar;
    ChartHeaderBar m_headerBar;
#if defined(VC_ENABLE_ENGINE_HOST_BRIDGE)
    struct HostLiveSubscription {
        std::string chartId;
        MarketDataSource* source = nullptr;
        std::uint64_t generation = 0;
        std::shared_ptr<std::atomic<bool>> active;
    };
    struct PendingHostTick {
        std::string chartId;
        std::string subscriptionId;
        Tick tick;
        std::shared_ptr<std::atomic<bool>> active;
    };
    void stopHostLiveSubscriptions() noexcept;

    std::unique_ptr<DesktopHostBridge> m_hostBridge;
    std::unordered_map<std::string, tools::DrawingDocument> m_hostDrawings;
    std::unordered_map<std::string, HostLiveSubscription> m_hostLiveSubscriptions;
    std::mutex m_hostTicksMutex;
    std::deque<PendingHostTick> m_pendingHostTicks;
    std::uint64_t m_nextHostSubscriptionId = 1;
#endif
    bool m_hostShowDrawingToolbar = true;
    bool m_hostShowMenuBar = true;
    bool m_engineHostMode = false;
    bool m_hostChartCreated = false;
    std::uint64_t m_nextApiChartId = 1;
    bool m_showPineEditor = false;
    bool m_showTradingBuddy = false;
    TradingBuddy m_tradingBuddy;
    std::array<char, 128> m_pineScriptName{};
    std::array<char, 32768> m_pineSource{};
    std::string m_pineCompileMessage;
    std::shared_ptr<pine::Program> m_pineCompiledProgram;
    std::unordered_map<std::string, TimeAndSalesWindow> m_timeAndSalesWindows;
    std::unordered_map<std::string, DOMWindow> m_domWindows;
    bool m_showDOM = false;
    std::vector<std::string> m_domPanelIds;
    unsigned m_newDOMWindows = 0;
    std::uint64_t m_nextDOMWindowId = 1;
    std::vector<FloatingDOM> m_floatingDOMWindows;
    bool m_showTimeAndSales = false;
    std::unordered_map<std::string, OptionsChainWindow> m_optionsChainWindows;
    bool m_showOptionsChain = false;
    std::vector<std::string> m_optionsChainPanelIds;
    unsigned m_newOptionsChainWindows = 0;
    std::uint64_t m_nextOptionsChainWindowId = 1;
    std::vector<FloatingOptionsChain> m_floatingOptionsChains;
    std::unordered_map<std::string, StraddleStrangleChartWindow> m_straddleChartWindows;
    bool m_showStraddleChart = false;
    std::vector<std::string> m_straddleChartPanelIds;
    unsigned m_newStraddleChartWindows = 0;
    std::uint64_t m_nextStraddleChartWindowId = 1;
    std::vector<FloatingStraddleChart> m_floatingStraddleCharts;
    std::unordered_map<std::string, VannaCharmExposureWindow> m_vannaCharmWindows;
    bool m_showVannaCharm = false;
    std::vector<std::string> m_vannaCharmPanelIds;
    unsigned m_newVannaCharmWindows = 0;
    std::uint64_t m_nextVannaCharmWindowId = 1;
    std::vector<FloatingVannaCharm> m_floatingVannaCharmWindows;
    std::unordered_map<std::string, OptionHeatmapWindow> m_optionHeatmapWindows;
    bool m_showOptionHeatmap = false;
    std::vector<std::string> m_optionHeatmapPanelIds;
    unsigned m_newOptionHeatmapWindows = 0;
    std::uint64_t m_nextOptionHeatmapWindowId = 1;
    std::vector<FloatingOptionHeatmap> m_floatingOptionHeatmapWindows;
    std::unordered_map<std::string, OptionsFlowWindow> m_optionsFlowWindows;
    bool m_showOptionsFlow = false;
    std::vector<std::string> m_optionsFlowPanelIds;
    unsigned m_newOptionsFlowWindows = 0;
    std::uint64_t m_nextOptionsFlowWindowId = 1;
    std::vector<FloatingOptionsFlow> m_floatingOptionsFlowWindows;
    std::vector<std::string> m_timeAndSalesPanelIds;
    unsigned m_newTimeAndSalesWindows = 0;
    std::uint64_t m_nextTimeAndSalesWindowId = 1;
    std::vector<FloatingTimeAndSales> m_floatingTimeAndSales;
    MarketDataSource* m_marketDataSource = nullptr;
    ReplayControlCallbacks m_replayControls;
    EarningsAnnouncementMonitor m_earningsMonitor;
    std::string m_lastEarningsSymbol;
    std::string m_earningsResultSymbol;
    std::vector<ChartEventTag> m_earningsEvents;
    std::vector<Instrument> m_pendingInstruments;
    std::vector<IndicatorRegistration> m_pendingIndicators;
    SettingsPanel m_settings;
    std::unique_ptr<SyntheticFeed> m_feed;
    std::optional<ReplaySnapshot> m_pendingReplaySnapshot;
    std::unique_ptr<ReplayWindow> m_replayWindow;
    void launchReplayWindow();
    void createReplayWindow();

    bool m_running = true;
    bool m_rendererInitialized = false;
    double m_fps = 0.0;
};

} // namespace vc
