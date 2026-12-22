#pragma once

#include <optional>
#include <array>
#include <string_view>
#include <string>
#include <vector>
#include <vulkan/vulkan.h>

struct SDL_Window;

#include "charts/ChartLayout.h"
#include "data/Instrument.h"
#include "data/Timeframe.h"
#include "indicators/api/IndicatorRegistry.h"
#include "ui/LayoutPresetPicker.h"
#include "ui/tools/ToolsMenu.h"

namespace vc {

struct ChartHeaderAction {
    std::optional<Instrument> instrument;
    std::optional<std::string> indicatorName;
    std::optional<std::string> saveIndicatorTemplate, loadIndicatorTemplate;
    std::optional<bool> indicatorAutoRestore;
    bool openPineEditor = false;
    bool timeframeChanged = false;
    bool restoreChart = false;
    bool replayRequested = false;
    bool closeWindowRequested = false;
    std::optional<LayoutPreset> layoutPreset;
    std::optional<bool> footprintEnabled;
    std::optional<bool> clusterEnabled;
    std::optional<bool> tpoEnabled;
    bool toggleTradingBuddy = false;
    Timeframe timeframe;
};

class ChartHeaderBar {
public:
    void setActiveSymbol(std::string_view symbol);
    [[nodiscard]] bool instrumentSearchOpen() const noexcept { return m_showResults; }
    [[nodiscard]] ChartHeaderAction draw(const ChartLayout& layout,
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
                                         bool showTools = true,
                                         bool showReplay = true,
                                         SDL_Window* nativeWindow = nullptr,
                                         bool showLayout = true);
private:
    std::array<char, 65> m_templateName{};
    std::array<char, 128> m_search{};
    bool m_focusSearch = false;
    bool m_showResults = false;
    LayoutPresetPicker m_layoutPicker;
    ToolsMenu m_toolsMenu;
};

} // namespace vc
