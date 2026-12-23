#include "core/Application.h"
#include "core/UserPaths.h"

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>

#include <algorithm>
#include <cfloat>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <exception>
#include <iterator>
#include <limits>
#include <sstream>
#include <utility>

#include "charts/ChartLayout.h"
#include "core/Config.h"
#include "graphics/FrameRenderer.h"
#include "graphics/Swapchain.h"
#include "graphics/VulkanContext.h"
#include "tools/DrawingPrimitives.h"
#include "indicators/builtin/overlay/BollingerBands.h"
#include "indicators/builtin/overlay/DeltaProfile.h"
#include "indicators/builtin/overlay/LimitOrder.h"
#include "indicators/builtin/overlay/LiquidityHeatmap.h"
#include "indicators/builtin/overlay/GexHeatmap.h"
#include "indicators/builtin/overlay/OiWalls.h"
#include "indicators/builtin/overlay/OiProfile.h"
#include "indicators/builtin/overlay/MarketProfile.h"
#include "indicators/builtin/overlay/EMA.h"
#include "indicators/builtin/overlay/SMA.h"
#include "indicators/builtin/overlay/VWAP.h"
#include "indicators/builtin/overlay/OURegime.h"
#include "indicators/builtin/overlay/OrderFlowImbalance.h"
#include "indicators/builtin/overlay/StackedImbalance.h"
#include "indicators/builtin/overlay/InstitutionalLevels.h"
#include "indicators/custom/orderflow/BigTrades.h"
#include "indicators/ml/LorentzianClassification.h"
#include "indicators/ml/Venom930Breakout.h"
#include "indicators/builtin/pane/MACD.h"
#include "indicators/builtin/pane/RSI.h"
#include "indicators/builtin/pane/VolumePane.h"
#include "indicators/builtin/pane/VolumeDelta.h"
#include "indicators/builtin/pane/CVD.h"
#include "indicators/builtin/pane/SplitCVD.h"
#include "indicators/custom/PineScriptPaneIndicator.h"
#include "indicators/custom/PineScriptOverlayIndicator.h"
#include "pine/compiler.hpp"
#include "pine/engine.hpp"
#include "platform/Window.h"
#include "ui/InputState.h"
#include "ui/IndicatorLegend.h"
#include "ui/TimeframeToolbar.h"
#include "ui/Watermark.h"
#include "utils/Log.h"
#if defined(VC_ENABLE_ENGINE_HOST_BRIDGE)
#include "core/DesktopHostBridge.h"
#include <boost/json.hpp>
#endif

namespace vc {
namespace {

void offsetLayout(ChartLayout& layout, double x, double y)
{
    const auto offset = [x, y](Rect& rect) { rect.x += x; rect.y += y; };
    offset(layout.bounds); offset(layout.header); offset(layout.toolBar); offset(layout.plot);
    offset(layout.priceAxis); offset(layout.timeAxis); offset(layout.corner);
    for (auto& pane : layout.panes) { offset(pane.plot); offset(pane.axis); }
}

IndicatorPane& findOrCreatePane(Chart& chart, std::string_view name)
{
    auto& panes = chart.panes();
    const auto found = std::find_if(panes.begin(), panes.end(), [&](const IndicatorPane& pane) {
        return pane.name() == name;
    });
    return found == panes.end() ? chart.createPane(name) : *found;
}

bool pineProgramUsesOverlay(const pine::Program& program)
{
    for (const auto& statement : program.statements) {
        if (!statement || statement->kind != pine::StmtKind::ExprStmt || !statement->expr ||
            statement->expr->kind != pine::ExprKind::Call || statement->expr->children.empty())
            continue;
        const std::string callee = pine::calleePathOf(*statement->expr->children.front());
        if (callee != "indicator" && callee != "study") continue;
        for (const pine::Arg& argument : statement->expr->args) {
            if (argument.name == "overlay" && argument.value &&
                argument.value->kind == pine::ExprKind::Boolean)
                return argument.value->boolean;
        }
        return false;
    }
    return false;
}

std::string earningsLookupSymbol(std::string symbol)
{
    std::transform(symbol.begin(), symbol.end(), symbol.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    const auto colon = symbol.rfind(':');
    if (colon != std::string::npos) symbol.erase(0, colon + 1);
    if (symbol.size() > 3 && symbol.compare(symbol.size() - 3, 3, "-EQ") == 0) symbol.resize(symbol.size() - 3);
    return symbol;
}

} // namespace

Application::Application(AppConfig config, std::filesystem::path assetRoot)
    : m_config(std::move(config))
    , m_assetRoot(std::move(assetRoot))
    , m_configPath(userConfigPath())
    , m_interaction(m_config.interaction)
{
#if defined(VC_ENABLE_ENGINE_HOST_BRIDGE)
    auto& mainDrawings = m_hostDrawings.try_emplace("main").first->second;
    m_toolManager.setDrawingDocument(mainDrawings);
#endif
}

Application::~Application()
{
    if (m_chart) m_chart->saveIndicatorTemplate(indicatorTemplateDirectory() / "last-session.vct");
#if defined(VC_ENABLE_ENGINE_HOST_BRIDGE)
    stopHostLiveSubscriptions();
    if (m_hostBridge) m_hostBridge->stop();
#endif
    m_replayWindow.reset();
    if (m_rendererInitialized) {
        for (auto& [chart, renderer] : m_chartRenderers) { (void)chart; renderer->shutdown(); }
        m_chartRenderers.clear();
        m_rendererInitialized = false;
    }
    m_feed.reset();
    m_frameRenderer.reset();
    m_swapchain.reset();
    m_vulkan.reset();
    m_window.reset();
}

#if defined(VC_ENABLE_ENGINE_HOST_BRIDGE)
void Application::stopHostLiveSubscriptions() noexcept
{
    for (auto& [id, subscription] : m_hostLiveSubscriptions) {
        (void)id;
        subscription.active->store(false, std::memory_order_release);
        if (subscription.source)
            subscription.source->unsubscribe(subscription.generation);
    }
    m_hostLiveSubscriptions.clear();
    std::lock_guard lock(m_hostTicksMutex);
    m_pendingHostTicks.clear();
}
#endif

void Application::launchReplayWindow()
{
    if (m_replayWindow && m_replayWindow->window()) {
        SDL_RaiseWindow(m_replayWindow->window()->handle());
        return;
    }
    if (!m_activeChart) {
        log::error("Replay window could not start: no active chart is available.");
        return;
    }
    ReplaySnapshot snapshot;
    snapshot.instrument = m_activeChart->activeInstrument();
    snapshot.timeframe = m_activeChart->config().timeframe;
    const TimestampNs now = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    const TimestampNs currentBucket = snapshot.timeframe.bucketStart(now);
    for (const Candle& candle : m_activeChart->series().candles())
        if (candle.openTime < currentBucket) snapshot.history.candles.push_back(candle);
    snapshot.history.ticks = m_activeChart->recentTrades(4096);
    m_activeChart->marketDepth().readAllChanges(snapshot.history.marketDepth);
    std::erase_if(snapshot.history.ticks, [currentBucket](const Tick& tick) {
        return tick.timestamp >= currentBucket;
    });
    std::erase_if(snapshot.history.marketDepth, [currentBucket](const MarketDepthChange& update) {
        return update.timestamp >= currentBucket;
    });
    if (!m_pendingReplaySnapshot) m_pendingReplaySnapshot = std::move(snapshot);
}

void Application::createReplayWindow()
{
    if (!m_pendingReplaySnapshot) return;
    ReplaySnapshot snapshot = std::move(*m_pendingReplaySnapshot);
    m_pendingReplaySnapshot.reset();
    AppConfig replayConfig = m_config;
    const std::string symbol = snapshot.instrument.symbol;
    auto replay = std::make_unique<ReplayWindow>(std::move(replayConfig), m_assetRoot,
                                                std::move(snapshot));
    ImGuiContext* previousContext = ImGui::GetCurrentContext();
    if (!replay->initialize()) {
        if (previousContext) ImGui::SetCurrentContext(previousContext);
        log::error("Replay window failed to initialize. The live chart remains active.");
        return;
    }
    if (previousContext) ImGui::SetCurrentContext(previousContext);
    m_replayWindow = std::move(replay);
    log::info("Opened isolated replay window for %s", symbol.c_str());
}

void Application::setMarketDataSource(MarketDataSource* source)
{
    m_marketDataSource = source;
    m_usingBuiltinMarketSource = false;
    if (m_chart) m_chart->setMarketDataSource(source);
}

void Application::setInitialInstrument(Instrument instrument)
{
    if (!m_chart) m_initialInstrument = std::move(instrument);
    else if (m_marketDataSource && !instrument.symbol.empty())
        m_chart->setMarket(instrument, *m_marketDataSource);
}

void Application::addInstruments(std::vector<Instrument> instruments)
{
    if (m_chart) {
        for (const auto& chart : m_charts.charts()) chart->addInstruments(instruments);
    } else {
        m_pendingInstruments = std::move(instruments);
    }
}

bool Application::registerIndicator(std::string name, IndicatorKind kind,
                                    std::function<void(Chart&)> addToChart)
{
    if (m_chart)
        return m_chart->indicatorRegistry().registerIndicator(std::move(name), kind, std::move(addToChart));
    if (name.empty() || !addToChart) return false;
    m_pendingIndicators.push_back({std::move(name), kind, std::move(addToChart)});
    return true;
}

void Application::ensurePriceChartRenderer(Chart& chart)
{
    if (m_chartRenderers.contains(&chart)) return;
    chart.addOverlay<EMA>(20);
    chart.addOverlay<BollingerBands>(20, 2.0);
    auto& volumePane = chart.createPane("Volume");
    volumePane.addIndicator<VolumePane>();
    volumePane.heightPixels = 100.0f;
    auto& rsiPane = chart.createPane("RSI");
    rsiPane.addIndicator<RSI>(14);
    rsiPane.heightPixels = 120.0f;
    auto& macdPane = chart.createPane("MACD");
    macdPane.addIndicator<MACD>(12, 26, 9);
    macdPane.heightPixels = 120.0f;
    if (indicatorAutoRestoreEnabled())
        chart.loadIndicatorTemplate(indicatorTemplateDirectory() / "last-session.vct");
    auto renderer = std::make_unique<ChartRenderer>();
    renderer->initialize(*m_vulkan, m_swapchain->format(), m_config.render,
                         m_config.style, m_assetRoot / "shaders");
    m_chartRenderers.emplace(&chart, std::move(renderer));
}

void Application::processHostCommands()
{
#if defined(VC_ENABLE_ENGINE_HOST_BRIDGE)
    if (!m_hostBridge) return;
    namespace json = boost::json;
    const auto error = [](std::string code, std::string message) {
        return json::object{{"code", std::move(code)}, {"message", std::move(message)}};
    };
    const auto fail = [&](std::string code, std::string message) {
        return json::object{{"error", error(std::move(code), std::move(message))}};
    };
    const auto getString = [](const json::object& object, std::string_view key) -> std::optional<std::string> {
        const auto found = object.find(key);
        if (found == object.end() || !found->value().is_string()) return std::nullopt;
        return std::string(found->value().as_string());
    };
    const auto getNumber = [](const json::object& object, std::string_view key) -> std::optional<double> {
        const auto found = object.find(key);
        if (found == object.end() || !found->value().is_number()) return std::nullopt;
        const double value = found->value().to_number<double>();
        return std::isfinite(value) ? std::optional<double>(value) : std::nullopt;
    };
    const auto getColor = [&](const json::object& object) -> std::optional<Color> {
        const auto found = object.find("color");
        if (found == object.end()) return Color{0.72f, 0.79f, 0.9f, 1.0f};
        if (!found->value().is_string()) return std::nullopt;
        const std::string colorText(found->value().as_string());
        const std::string_view text = colorText;
        const std::string_view digits = !text.empty() && text.front() == '#' ? text.substr(1) : text;
        if ((digits.size() != 6 && digits.size() != 8) ||
            !std::all_of(digits.begin(), digits.end(), [](unsigned char ch) { return std::isxdigit(ch) != 0; }))
            return std::nullopt;
        return Color::fromHex(text, Color{0.72f, 0.79f, 0.9f, 1.0f});
    };
    const auto drawingJson = [](const tools::Drawing& drawing) {
        const Color color = drawing.styleColor();
        json::object result{{"drawing_id", drawing.id()}, {"type", drawing.kind()},
            {"locked", drawing.locked}, {"color", json::array{color.r, color.g, color.b, color.a}},
            {"width", drawing.styleWidth()}};
        json::object geometry;
        const auto addPoint = [&geometry](std::string_view prefix, tools::ToolPoint point) {
            geometry[std::string(prefix) + "_index"] = point.index;
            geometry[std::string(prefix) + "_price"] = point.price;
        };
        if (const auto* segment = dynamic_cast<const tools::SegmentDrawing*>(&drawing)) {
            addPoint("start", segment->firstPoint()); addPoint("end", segment->secondPoint());
        } else if (const auto* horizontal = dynamic_cast<const tools::HorizontalDrawing*>(&drawing)) {
            geometry["price"] = horizontal->price();
            geometry["ray"] = horizontal->isRay();
            geometry["start_index"] = horizontal->startIndex();
        } else if (const auto* vertical = dynamic_cast<const tools::VerticalDrawing*>(&drawing)) {
            geometry["index"] = vertical->index();
        } else if (const auto* rectangle = dynamic_cast<const tools::RectangleDrawing*>(&drawing)) {
            addPoint("start", rectangle->firstPoint()); addPoint("end", rectangle->secondPoint());
        } else if (const auto* fibonacci = dynamic_cast<const tools::FibonacciDrawing*>(&drawing)) {
            addPoint("start", fibonacci->firstPoint()); addPoint("end", fibonacci->secondPoint());
        } else if (const auto* label = dynamic_cast<const tools::LabelDrawing*>(&drawing)) {
            addPoint("anchor", label->anchor()); geometry["text"] = label->text();
        }
        result["geometry"] = std::move(geometry);
        return result;
    };
    const auto drawingDocument = [&](const std::string& id) -> tools::DrawingDocument* {
        if (!m_charts.find(id)) return nullptr;
        const auto found = m_hostDrawings.find(id);
        return found == m_hostDrawings.end() ? nullptr : &found->second;
    };
    auto commands = m_hostBridge->takeCommands();
    for (const auto& command : commands) {
        json::object response;
        try {
            const auto& params = command.payload;
            const auto chartId = getString(params, "chart_id");
            const auto requireChart = [&]() -> Chart* {
                return chartId ? m_charts.find(*chartId) : nullptr;
            };

            if (command.name == "chart.create") {
                const auto symbol = getString(params, "symbol");
                if (!symbol || symbol->empty()) {
                    response = fail("invalid_params", "'symbol' must be a non-empty string.");
                } else {
                    const auto timeframeText = getString(params, "timeframe").value_or("1m");
                    const auto timeframe = Timeframe::parse(timeframeText);
                    const auto type = getString(params, "chart_type").value_or("candlestick");
                    std::vector<Candle> suppliedBars;
                    bool hasSuppliedBars = false;
                    bool barsValid = true;
                    if (const auto* bars = params.if_contains("bars")) {
                        hasSuppliedBars = true;
                        if (!bars->is_array() || bars->as_array().empty() || bars->as_array().size() > 2000) {
                            barsValid = false;
                        } else {
                            const auto number = [](const json::object& object, std::string_view key) -> std::optional<double> {
                                const auto* value = object.if_contains(key);
                                if (!value || !value->is_number()) return std::nullopt;
                                return value->to_number<double>();
                            };
                            suppliedBars.reserve(bars->as_array().size());
                            for (const auto& item : bars->as_array()) {
                                if (!item.is_object()) { barsValid = false; break; }
                                const auto& bar = item.as_object();
                                const auto time = number(bar, "time");
                                const auto open = number(bar, "open");
                                const auto high = number(bar, "high");
                                const auto low = number(bar, "low");
                                const auto close = number(bar, "close");
                                const auto volume = number(bar, "volume");
                                constexpr double maxSeconds = static_cast<double>(std::numeric_limits<TimestampNs>::max()) / 1'000'000'000.0;
                                if (!time || !open || !high || !low || !close || !volume ||
                                    !std::isfinite(*time) || std::floor(*time) != *time ||
                                    *time < 0.0 || *time > maxSeconds ||
                                    !std::isfinite(*open) || !std::isfinite(*high) ||
                                    !std::isfinite(*low) || !std::isfinite(*close) ||
                                    !std::isfinite(*volume) || *volume < 0.0 ||
                                    *high < std::max(*open, *close) || *low > std::min(*open, *close) || *high < *low) {
                                    barsValid = false;
                                    break;
                                }
                                const auto timestamp = static_cast<TimestampNs>(*time) * 1'000'000'000LL;
                                if (!suppliedBars.empty() && timestamp <= suppliedBars.back().openTime) {
                                    barsValid = false;
                                    break;
                                }
                                suppliedBars.push_back({timestamp, *open, *high, *low, *close, *volume});
                            }
                        }
                    }
                    if (!timeframe) response = fail("invalid_params", "Unsupported timeframe.");
                    else if (type != "candlestick") response = fail("unsupported_chart_type", "Only candlestick charts are currently supported.");
                    else if (hasSuppliedBars && !barsValid) response = fail("invalid_bars", "'bars' must contain 1 to 2000 ascending, valid OHLCV records with Unix-second timestamps.");
                    else if (!hasSuppliedBars && !m_marketDataSource) response = fail("data_source_unavailable", "Provide a 'bars' array or connect a market-data source.");
                    else {
                        const bool usePrimaryChart = m_engineHostMode && !m_hostChartCreated;
                        const std::string newId = usePrimaryChart ? "main"
                            : "api-chart-" + std::to_string(m_nextApiChartId++);
                        Chart* chartPtr = usePrimaryChart ? m_chart : nullptr;
                        if (chartPtr) {
                            chartPtr->setTimeframe(*timeframe);
                        } else {
                            ChartConfig config = m_config.chart;
                            config.symbol = *symbol;
                            config.timeframe = *timeframe;
                            chartPtr = &m_charts.createChart(newId, config);
                            chartPtr->addInstruments(m_chart->instruments().all());
                            chartPtr->setMarketDepthHistoryDirectory(m_assetRoot / "data" / "liquidity");
                            chartPtr->setFootprintSettings(m_config.style.footprintMaxLevels,
                                m_config.style.footprintMinLevelTicks, m_config.style.footprintMaxLevelTicks);
                            for (const auto& registration : m_chart->indicatorRegistry().all())
                                chartPtr->indicatorRegistry().registerIndicator(registration.name, registration.kind,
                                                                                registration.addToChart);
                        }
                        Chart& chart = *chartPtr;
                        Instrument instrument;
                        instrument.symbol = *symbol;
                        instrument.name = *symbol;
                        for (const auto& listed : chart.instruments().all())
                            if (listed.symbol == *symbol) { instrument = listed; break; }
                        if (hasSuppliedBars) {
                            chart.setHistoricalInstrument(instrument);
                            chart.loadHistoricalCandles(suppliedBars);
                        } else {
                            chart.setMarket(instrument, *m_marketDataSource);
                        }
                        if (!usePrimaryChart) {
                            ensurePriceChartRenderer(chart);
                            m_hostDrawings.try_emplace(newId);
                            m_layoutManager.addPanel(newId, newId, ChartPanelType::Price);
                            const std::size_t count = m_layoutManager.panels().size();
                            const LayoutPreset preset = count <= 1 ? LayoutPreset::OnePanel
                                : count == 2 ? LayoutPreset::TwoHorizontal
                                : count == 3 ? LayoutPreset::ThreeLeft
                                : count == 4 ? LayoutPreset::FourPanelGrid : LayoutPreset::FiveLeftTall;
                            m_layoutManager.setPreset(preset);
                        }
                        if (const auto show = params.if_contains("show_drawing_toolbar"); show && show->is_bool())
                            m_hostShowDrawingToolbar = show->as_bool();
                        if (const auto show = params.if_contains("show_menu_bar"); show && show->is_bool())
                            m_hostShowMenuBar = show->as_bool();
                        m_activeChart = &chart;
                        m_selectedPanelId = newId;
                        m_lastChartId = newId;
                        if (m_engineHostMode) m_hostChartCreated = true;
                        response = {{"result", json::object{{"chart_id", newId}, {"symbol", *symbol},
                            {"timeframe", timeframe->toString()}, {"chart_type", "candlestick"},
                            {"candle_count", chart.series().size()}, {"data_source", hasSuppliedBars ? "request" : "desktop"},
                            {"renderer_initialized", true}}}};
                    }
                }
            } else if (command.name == "chart.close") {
                if (!chartId) response = fail("invalid_params", "'chart_id' is required.");
                else if (*chartId == "main") response = fail("primary_chart", "The primary desktop chart cannot be closed through the API.");
                else if (!m_charts.find(*chartId)) response = fail("not_found", "No chart has that ID.");
                else {
                    Chart* chart = m_charts.find(*chartId);
                    const bool wasActive = m_activeChart == chart || m_selectedPanelId == *chartId;
                    if (wasActive)
                        m_toolManager.setDrawingDocument(m_hostDrawings.at("main"));
                    for (auto subscription = m_hostLiveSubscriptions.begin();
                         subscription != m_hostLiveSubscriptions.end();) {
                        if (subscription->second.chartId != *chartId) { ++subscription; continue; }
                        subscription->second.active->store(false, std::memory_order_release);
                        subscription->second.source->unsubscribe(subscription->second.generation);
                        subscription = m_hostLiveSubscriptions.erase(subscription);
                    }
                    if (auto renderer = m_chartRenderers.find(chart); renderer != m_chartRenderers.end()) {
                        renderer->second->shutdown();
                        m_chartRenderers.erase(renderer);
                    }
                    m_layoutManager.removePanel(*chartId);
                    m_charts.removeChart(*chartId);
                    m_hostDrawings.erase(*chartId);
                    if (m_activeChart == chart || m_selectedPanelId == *chartId) {
                        m_activeChart = m_chart;
                        m_selectedPanelId = "main";
                        m_lastChartId = "main";
                    }
                    response = {{"result", json::object{{"closed", true}, {"chart_id", *chartId}}}};
                }
            } else if (command.name == "chart.list") {
                json::array charts;
                for (const auto& panel : m_layoutManager.panels()) {
                    const Chart* chart = m_charts.find(panel.chartId);
                    if (!chart) continue;
                    charts.emplace_back(json::object{{"chart_id", panel.chartId},
                        {"symbol", chart->config().symbol}, {"timeframe", chart->config().timeframe.toString()},
                        {"visible", panel.visible}});
                }
                response = {{"result", json::object{{"charts", std::move(charts)}}}};
            } else if (command.name == "chart.get_state") {
                Chart* chart = requireChart();
                if (!chart) response = fail("not_found", "'chart_id' is missing or does not exist.");
                else {
                    const auto* panel = m_layoutManager.find(*chartId);
                    response = {{"result", json::object{{"chart_id", *chartId},
                        {"symbol", chart->config().symbol}, {"timeframe", chart->config().timeframe.toString()},
                        {"chart_type", "candlestick"}, {"candle_count", chart->series().size()},
                        {"market_loading", chart->marketLoading()}, {"market_error", chart->marketError()},
                        {"drawing_count", m_hostDrawings.contains(*chartId) ? m_hostDrawings.at(*chartId).size() : 0},
                        {"visible", panel && panel->visible}, {"show_drawing_toolbar", m_hostShowDrawingToolbar},
                        {"show_menu_bar", m_hostShowMenuBar}}}};
                }
            } else if (command.name == "datasource.list") {
                const bool active = m_marketDataSource != nullptr;
                json::value activeId = nullptr;
                if (active) activeId = m_usingBuiltinMarketSource ? "demo" : "active";
                response = {{"result", json::object{{"data_sources", json::array{
                    json::object{{"id", "active"}, {"available", active},
                        {"synthetic", m_usingBuiltinMarketSource}},
                    json::object{{"id", "demo"}, {"available", !active || m_usingBuiltinMarketSource},
                        {"synthetic", true}}}}, {"active_data_source_id", std::move(activeId)}}}};
            } else if (command.name == "datasource.use_demo") {
                if (m_marketDataSource && !m_usingBuiltinMarketSource) {
                    response = fail("data_source_already_active", "A desktop market-data source is already active.");
                } else {
                    if (!m_builtinMarketSource)
                        m_builtinMarketSource = std::make_unique<DemoMarketDataSource>();
                    m_marketDataSource = m_builtinMarketSource.get();
                    m_usingBuiltinMarketSource = true;
                    response = {{"result", json::object{{"data_source_id", "demo"},
                        {"synthetic", true}, {"connected", true}}}};
                }
            } else if (command.name == "market.subscribe_ticks") {
                Chart* chart = requireChart();
                if (!chartId || !chart) {
                    response = fail("not_found", "Existing 'chart_id' is required.");
                } else if (!m_marketDataSource) {
                    response = fail("data_source_unavailable", "Select an active desktop source or call datasource.use_demo first.");
                } else {
                    const Instrument instrument = chart->activeInstrument();
                    const auto requestedSymbol = getString(params, "symbol");
                    if (instrument.symbol.empty() || (requestedSymbol && *requestedSymbol != instrument.symbol)) {
                        response = fail("symbol_mismatch", "The subscription symbol must match the chart's active instrument.");
                    } else {
                        const std::string subscriptionId = "live-sub-" + std::to_string(m_nextHostSubscriptionId++);
                        const std::uint64_t generation = nextMarketDataGeneration();
                        auto active = std::make_shared<std::atomic<bool>>(true);
                        const std::string chartKey = *chartId;
                        const std::string symbol = instrument.symbol;
                        MarketDataSource* const source = m_marketDataSource;
                        try {
                            source->subscribeLive(instrument, generation,
                                [this, active, chartKey, subscriptionId, symbol]
                                (std::uint64_t callbackGeneration, Tick tick) {
                                    if (!active->load(std::memory_order_acquire)) return;
                                    {
                                        std::lock_guard lock(m_hostTicksMutex);
                                        if (!active->load(std::memory_order_relaxed)) return;
                                        if (m_pendingHostTicks.size() >= 8192) m_pendingHostTicks.pop_front();
                                        m_pendingHostTicks.push_back({chartKey, subscriptionId, tick, active});
                                    }
                                    if (m_hostBridge) {
                                        json::object tickPayload;
                                        tickPayload["timestamp_ns"] = tick.timestamp;
                                        tickPayload["timestamp"] = static_cast<double>(tick.timestamp) / 1'000'000'000.0;
                                        tickPayload["price"] = tick.price;
                                        tickPayload["quantity"] = tick.quantity;
                                        tickPayload["side"] = tick.side == TradeSide::Buy ? "buy" :
                                            tick.side == TradeSide::Sell ? "sell" : "unknown";
                                        tickPayload["sequence"] = tick.sequence;
                                        tickPayload["bid"] = tick.bid;
                                        tickPayload["ask"] = tick.ask;
                                        json::object eventPayload;
                                        eventPayload["subscription_id"] = subscriptionId;
                                        eventPayload["chart_id"] = chartKey;
                                        eventPayload["symbol"] = symbol;
                                        eventPayload["generation"] = callbackGeneration;
                                        eventPayload["tick"] = std::move(tickPayload);
                                        m_hostBridge->emitEvent("market.tick", std::move(eventPayload));
                                    }
                                });
                            m_hostLiveSubscriptions.emplace(subscriptionId,
                                HostLiveSubscription{chartKey, source, generation, std::move(active)});
                            response = {{"result", json::object{{"subscription_id", subscriptionId},
                                {"chart_id", chartKey}, {"symbol", symbol},
                                {"data_source_id", m_usingBuiltinMarketSource ? "demo" : "active"},
                                {"synthetic", m_usingBuiltinMarketSource}}}};
                        } catch (const std::exception& exception) {
                            active->store(false, std::memory_order_release);
                            source->unsubscribe(generation);
                            response = fail("subscription_failed", exception.what());
                        } catch (...) {
                            active->store(false, std::memory_order_release);
                            source->unsubscribe(generation);
                            response = fail("subscription_failed", "Market-data provider rejected the subscription.");
                        }
                    }
                }
            } else if (command.name == "market.unsubscribe_ticks") {
                const auto subscriptionId = getString(params, "subscription_id");
                const auto found = subscriptionId ? m_hostLiveSubscriptions.find(*subscriptionId)
                                                  : m_hostLiveSubscriptions.end();
                if (!subscriptionId) response = fail("invalid_params", "'subscription_id' is required.");
                else if (found == m_hostLiveSubscriptions.end()) response = fail("not_found", "No live subscription has that ID.");
                else {
                    found->second.active->store(false, std::memory_order_release);
                    found->second.source->unsubscribe(found->second.generation);
                    m_hostLiveSubscriptions.erase(found);
                    response = {{"result", json::object{{"subscription_id", *subscriptionId}, {"unsubscribed", true}}}};
                }
            } else if (command.name == "chart.set_symbol") {
                Chart* chart = requireChart();
                const auto symbol = getString(params, "symbol");
                if (!chart || !symbol || symbol->empty()) response = fail("invalid_params", "Existing 'chart_id' and non-empty 'symbol' are required.");
                else if (!m_marketDataSource) response = fail("data_source_unavailable", "This desktop has no active market-data source.");
                else {
                    Instrument instrument;
                    instrument.symbol = *symbol;
                    instrument.name = *symbol;
                    for (const auto& listed : chart->instruments().all())
                        if (listed.symbol == *symbol) { instrument = listed; break; }
                    chart->setMarket(instrument, *m_marketDataSource);
                    response = {{"result", json::object{{"chart_id", *chartId}, {"symbol", *symbol}}}};
                }
            } else if (command.name == "chart.set_timeframe") {
                Chart* chart = requireChart();
                const auto timeframeText = getString(params, "timeframe");
                const auto timeframe = timeframeText ? Timeframe::parse(*timeframeText) : std::nullopt;
                if (!chart || !timeframe) response = fail("invalid_params", "Existing 'chart_id' and valid 'timeframe' are required.");
                else {
                    chart->setTimeframe(*timeframe);
                    response = {{"result", json::object{{"chart_id", *chartId}, {"timeframe", timeframe->toString()}}}};
                }
            } else if (command.name == "chart.set_type") {
                Chart* chart = requireChart();
                const auto type = getString(params, "chart_type");
                if (!chart || !type) response = fail("invalid_params", "Existing 'chart_id' and 'chart_type' are required.");
                else if (*type != "candlestick") response = fail("unsupported_chart_type", "Only candlestick charts are currently supported.");
                else response = {{"result", json::object{{"chart_id", *chartId}, {"chart_type", "candlestick"}}}};
            } else if (command.name == "drawing.create") {
                Chart* chart = requireChart();
                const auto type = getString(params, "type");
                tools::DrawingDocument* document = chartId ? drawingDocument(*chartId) : nullptr;
                const auto color = getColor(params);
                const auto widthValue = getNumber(params, "width");
                const bool widthPresent = params.contains("width");
                const float width = widthValue ? static_cast<float>(*widthValue) : 2.0f;
                if (!chart || !document || !type || !color || (widthPresent && !widthValue) ||
                    (widthValue && (*widthValue < 0.5 || *widthValue > 6.0))) {
                    response = fail("invalid_params", "Existing 'chart_id', supported 'type', valid color, and width from 0.5 to 6 are required.");
                } else if (document->size() >= 5000) {
                    response = fail("drawing_limit", "A chart can contain at most 5,000 drawings.");
                } else {
                    const auto x1 = getNumber(params, "x1");
                    const auto y1 = getNumber(params, "y1");
                    const auto x2 = getNumber(params, "x2");
                    const auto y2 = getNumber(params, "y2");
                    const auto price = getNumber(params, "price");
                    std::unique_ptr<tools::Drawing> drawing;
                    if (*type == "trend-line" || *type == "ray" || *type == "extended-line" ||
                        *type == "rectangle" || *type == "fibonacci") {
                        if (x1 && y1 && x2 && y2) {
                            const tools::ToolPoint first{*x1, *y1}, second{*x2, *y2};
                            if (*type == "trend-line") drawing = std::make_unique<tools::SegmentDrawing>(first, second, *color);
                            else if (*type == "ray") drawing = std::make_unique<tools::SegmentDrawing>(first, second, *color, "", tools::SegmentMode::Ray);
                            else if (*type == "extended-line") drawing = std::make_unique<tools::SegmentDrawing>(first, second, *color, "", tools::SegmentMode::Extended);
                            else if (*type == "rectangle") drawing = std::make_unique<tools::RectangleDrawing>(first, second, *color);
                            else drawing = std::make_unique<tools::FibonacciDrawing>(first, second, *color);
                        }
                    } else if (*type == "horizontal-line" || *type == "horizontal-ray") {
                        const auto linePrice = price ? price : y1;
                        if (linePrice) drawing = std::make_unique<tools::HorizontalDrawing>(
                            *linePrice, *color, *type == "horizontal-ray", x1.value_or(0.0));
                    } else if (*type == "vertical-line") {
                        if (x1) drawing = std::make_unique<tools::VerticalDrawing>(*x1, *color);
                    } else if (*type == "text") {
                        const auto text = getString(params, "text");
                        if (x1 && y1 && text && !text->empty() && text->size() <= 1024)
                            drawing = std::make_unique<tools::LabelDrawing>(tools::ToolPoint{*x1, *y1}, *text, *color);
                    }
                    if (!drawing) {
                        response = fail("invalid_params", "Unsupported drawing type or missing coordinates. Supported types: trend-line, ray, extended-line, horizontal-line, horizontal-ray, vertical-line, rectangle, fibonacci, text.");
                    } else {
                        tools::Drawing* created = document->add(std::move(drawing), *type);
                        created->setStyle(*color, width);
                        response = {{"result", json::object{{"chart_id", *chartId},
                            {"drawing", drawingJson(*created)}}}};
                    }
                }
            } else if (command.name == "drawing.list") {
                tools::DrawingDocument* document = chartId ? drawingDocument(*chartId) : nullptr;
                const auto type = getString(params, "type");
                const bool typePresent = params.contains("type");
                const auto offsetValue = getNumber(params, "offset");
                const auto limitValue = getNumber(params, "limit");
                const bool offsetPresent = params.contains("offset");
                const bool limitPresent = params.contains("limit");
                const bool paginationValid = (!offsetPresent || (offsetValue && *offsetValue >= 0.0 &&
                    *offsetValue <= 1'000'000.0 && std::floor(*offsetValue) == *offsetValue)) &&
                    (!limitPresent || (limitValue && *limitValue >= 1.0 && *limitValue <= 500.0 &&
                    std::floor(*limitValue) == *limitValue));
                const std::size_t offset = offsetValue && paginationValid
                    ? static_cast<std::size_t>(*offsetValue) : 0;
                const std::size_t limit = limitValue && paginationValid
                    ? static_cast<std::size_t>(*limitValue) : 100;
                if (!document) response = fail("not_found", "Existing 'chart_id' is required.");
                else if ((typePresent && !type) || !paginationValid)
                    response = fail("invalid_params", "'type' must be a string, 'offset' an integer from 0 to 1,000,000, and 'limit' an integer from 1 to 500.");
                else {
                    json::array drawings;
                    std::size_t total = 0;
                    for (std::size_t i = 0; i < document->size(); ++i) {
                        const auto* drawing = document->at(i);
                        if (!drawing || (type && drawing->kind() != *type)) continue;
                        if (total >= offset && drawings.size() < limit) drawings.emplace_back(drawingJson(*drawing));
                        ++total;
                    }
                    response = {{"result", json::object{{"chart_id", *chartId}, {"drawings", std::move(drawings)},
                        {"total", total}, {"offset", offset}, {"limit", limit}}}};
                }
            } else if (command.name == "drawing.find") {
                tools::DrawingDocument* document = chartId ? drawingDocument(*chartId) : nullptr;
                const auto drawingId = getString(params, "drawing_id");
                const auto* drawing = document && drawingId ? document->findById(*drawingId) : nullptr;
                if (!document || !drawingId) response = fail("invalid_params", "Existing 'chart_id' and 'drawing_id' are required.");
                else if (!drawing) response = fail("not_found", "No drawing has that ID on this chart.");
                else response = {{"result", json::object{{"chart_id", *chartId}, {"drawing", drawingJson(*drawing)}}}};
            } else if (command.name == "drawing.delete") {
                tools::DrawingDocument* document = chartId ? drawingDocument(*chartId) : nullptr;
                const auto drawingId = getString(params, "drawing_id");
                if (!document || !drawingId) response = fail("invalid_params", "Existing 'chart_id' and 'drawing_id' are required.");
                else if (!document->eraseById(*drawingId)) response = fail("not_found", "No drawing has that ID on this chart.");
                else response = {{"result", json::object{{"chart_id", *chartId}, {"drawing_id", *drawingId}, {"deleted", true}}}};
            } else if (command.name == "chart.show_drawing_toolbar" || command.name == "chart.hide_drawing_toolbar") {
                m_hostShowDrawingToolbar = command.name == "chart.show_drawing_toolbar";
                response = {{"result", json::object{{"show_drawing_toolbar", m_hostShowDrawingToolbar}}}};
            } else if (command.name == "chart.show_menu_bar" || command.name == "chart.hide_menu_bar") {
                m_hostShowMenuBar = command.name == "chart.show_menu_bar";
                response = {{"result", json::object{{"show_menu_bar", m_hostShowMenuBar}}}};
            } else {
                response = fail("host_method_not_found", "Desktop host does not implement this command.");
            }
        } catch (const std::exception& exception) {
            response = fail("host_operation_failed", exception.what());
        } catch (...) {
            response = fail("host_operation_failed", "Desktop host operation failed.");
        }
        m_hostBridge->respond(command.correlationId, std::move(response));
    }
#endif
}

bool Application::initialize()
{
    try {
        m_window = std::make_unique<Window>(m_config.window);
        m_window->setIcon(m_assetRoot / "assets" / "appImages" / "venom-candle-64.png");
        m_vulkan = std::make_unique<VulkanContext>(m_window->handle(), m_config.render.enableValidation);
        m_swapchain = std::make_unique<Swapchain>(*m_vulkan, m_window->handle(), m_config.window.vsync);
        m_frameRenderer = std::make_unique<FrameRenderer>(*m_vulkan,
                                                          *m_swapchain,
                                                          m_window->handle(),
                                                          m_config.render,
                                                          m_config.ui,
                                                          m_assetRoot);
        if (!m_marketDataSource && !m_engineHostMode) {
            m_builtinMarketSource = std::make_unique<DemoMarketDataSource>();
            m_marketDataSource = m_builtinMarketSource.get();
            m_usingBuiltinMarketSource = true;
        }
        m_chart = &m_charts.createChart("main", m_config.chart);
        m_activeChart = m_chart;
        if (m_initialInstrument && !m_initialInstrument->symbol.empty())
            m_chart->setHistoricalInstrument(*m_initialInstrument);
        m_chart->setMarketDepthHistoryDirectory(m_assetRoot / "data" / "liquidity");
        m_layoutManager.addPanel("main", "main", ChartPanelType::Price);
        m_selectedPanelId = "main";
        m_chart->setFootprintSettings(m_config.style.footprintMaxLevels,
            m_config.style.footprintMinLevelTicks, m_config.style.footprintMaxLevelTicks);
        if (!m_engineHostMode) m_chart->setMarketDataSource(m_marketDataSource);
        m_chart->addInstruments(std::move(m_pendingInstruments));
        if (m_chart->instruments().all().empty()) {
            m_chart->addInstruments({
                {"SIM:DEMO", "Demo Test Index", "DEMO", "SIM", true, true},
                {"SIM:DEMO2", "Demo Test Instrument", "DEMO2", "SIM"},
            });
        }
        auto mainRenderer = std::make_unique<ChartRenderer>();
        mainRenderer->initialize(*m_vulkan, m_swapchain->format(), m_config.render,
                                 m_config.style, m_assetRoot / "shaders");
        m_chartRenderers.emplace(m_chart, std::move(mainRenderer));
        m_rendererInitialized = true;
        auto& indicatorRegistry = m_chart->indicatorRegistry();
        indicatorRegistry.registerIndicator("SMA", IndicatorKind::Overlay,
            [](Chart& chart) { chart.addOverlay<SMA>(20); });
        indicatorRegistry.registerIndicator("EMA", IndicatorKind::Overlay,
            [](Chart& chart) { chart.addOverlay<EMA>(20); });
        indicatorRegistry.registerIndicator("Bollinger Bands", IndicatorKind::Overlay,
            [](Chart& chart) { chart.addOverlay<BollingerBands>(20, 2.0); });
        indicatorRegistry.registerIndicator("VWAP", IndicatorKind::Overlay,
            [](Chart& chart) { chart.addOverlay<VWAP>(); });
        indicatorRegistry.registerIndicator("OU Regime", IndicatorKind::Overlay,
            [](Chart& chart) { chart.addOverlay<OURegime>(); });
        indicatorRegistry.registerIndicator("Delta Profile", IndicatorKind::Overlay,
            [](Chart& chart) { chart.addOverlay<DeltaProfile>(); });
        const auto indicatorStateDirectory = userIndicatorDirectory(m_assetRoot);
        const auto marketProfileStateDirectory = indicatorStateDirectory / "TimeProfile";
        indicatorRegistry.registerIndicator("Time Profile", IndicatorKind::Overlay,
            [marketProfileStateDirectory](Chart& chart) {
                chart.addOverlay<MarketProfile>(marketProfileStateDirectory);
            });
        indicatorRegistry.registerIndicator("Limit Order", IndicatorKind::Overlay,
            [](Chart& chart) { chart.addOverlay<LimitOrder>(); });
        indicatorRegistry.registerIndicator("Liquidity Heatmap", IndicatorKind::Overlay,
            [](Chart& chart) { chart.addOverlay<LiquidityHeatmap>(); });
        const auto gexSettingsPath = indicatorStateDirectory / "GEXHeatmap" / "settings.txt";
        indicatorRegistry.registerIndicator("GEX Heatmap", IndicatorKind::Overlay,
            [gexSettingsPath](Chart& chart) { chart.addOverlay<GexHeatmap>(gexSettingsPath); });
        const auto oiWallsSettingsPath = indicatorStateDirectory / "OIWalls" / "settings.txt";
        indicatorRegistry.registerIndicator("OI Walls", IndicatorKind::Overlay,
            [oiWallsSettingsPath](Chart& chart) { chart.addOverlay<OiWalls>(oiWallsSettingsPath); });
        const auto oiProfileSettingsPath = indicatorStateDirectory / "OIProfile" / "settings.txt";
        indicatorRegistry.registerIndicator("OI Profile", IndicatorKind::Overlay,
            [oiProfileSettingsPath](Chart& chart) { chart.addOverlay<OiProfile>(oiProfileSettingsPath); });
        const auto bigTradesStateDirectory = indicatorStateDirectory / "orderflow" / "BigTrades";
        indicatorRegistry.registerIndicator("Big Trades", IndicatorKind::Overlay,
            [bigTradesStateDirectory](Chart& chart) {
                chart.addOverlay<BigTrades>(bigTradesStateDirectory);
            });
        indicatorRegistry.registerIndicator("Lorentzian Classification", IndicatorKind::Overlay,
            [](Chart& chart) {
                chart.addOverlay<LorentzianClassification>(chart.marketDataSource(),
                    chart.instruments(), chart.activeInstrument());
            });
        indicatorRegistry.registerIndicator("Venom 930 Breakout", IndicatorKind::Overlay,
            [](Chart& chart) {
                chart.addOverlay<Venom930Breakout>(chart.marketDataSource(),
                    chart.instruments(), chart.activeInstrument());
            });
        indicatorRegistry.registerIndicator("Volume", IndicatorKind::Pane,
            [](Chart& chart) { findOrCreatePane(chart, "Volume").addIndicator<VolumePane>(); });
        indicatorRegistry.registerIndicator("Volume Delta", IndicatorKind::Pane,
            [](Chart& chart) { findOrCreatePane(chart, "Volume Delta").addIndicator<VolumeDelta>(); });
        indicatorRegistry.registerIndicator("CVD", IndicatorKind::Pane,
            [](Chart& chart) { findOrCreatePane(chart, "CVD").addIndicator<CVD>(); });
        indicatorRegistry.registerIndicator("RSI", IndicatorKind::Pane,
            [](Chart& chart) { findOrCreatePane(chart, "RSI").addIndicator<RSI>(14); });
        indicatorRegistry.registerIndicator("MACD", IndicatorKind::Pane,
            [](Chart& chart) { findOrCreatePane(chart, "MACD").addIndicator<MACD>(12, 26, 9); });
        indicatorRegistry.registerIndicator("Order Flow Imbalance", IndicatorKind::Overlay,
            [](Chart& chart) { chart.addOverlay<OrderFlowImbalance>(); });
        indicatorRegistry.registerIndicator("Stacked Imbalance", IndicatorKind::Overlay,
            [](Chart& chart) { chart.addOverlay<StackedImbalance>(); });
        indicatorRegistry.registerIndicator("Institutional Levels", IndicatorKind::Overlay,
            [](Chart& chart) {
                auto& levels = chart.addOverlay<InstitutionalLevels>();
                if (const auto* engine = chart.marketDataEngine()) levels.setInstrumentTickSize(engine->tickSize());
            });
        indicatorRegistry.registerIndicator("Split CVD", IndicatorKind::Pane,
            [](Chart& chart) { findOrCreatePane(chart, "Split CVD").addIndicator<SplitCVD>(); });
        for (auto& registration : m_pendingIndicators) {
            indicatorRegistry.registerIndicator(std::move(registration.name), registration.kind,
                                                std::move(registration.addToChart));
        }
        m_pendingIndicators.clear();
        // Only run the fallback synthetic generator when no market source is
        // configured. Running both providers made the live price move twice as
        // quickly and produced conflicting ticks for the same candle series.
        if (!m_marketDataSource && !m_engineHostMode) {
            m_feed = std::make_unique<SyntheticFeed>(m_config.demo, m_config.chart.timeframe);
            m_feed->seedHistory(*m_chart);
        }

        // ---- Indicators ----
        m_chart->addOverlay<EMA>(20);
        m_chart->addOverlay<BollingerBands>(20, 2.0);

        auto& volPane  = m_chart->createPane("Volume");
        volPane.addIndicator<VolumePane>();
        volPane.heightPixels = 100.0f;

        auto& rsiPane  = m_chart->createPane("RSI");
        rsiPane.addIndicator<RSI>(14);
        rsiPane.heightPixels = 120.0f;

        auto& macdPane = m_chart->createPane("MACD");
        macdPane.addIndicator<MACD>(12, 26, 9);
        macdPane.heightPixels = 120.0f;

        if (indicatorAutoRestoreEnabled())
            m_chart->loadIndicatorTemplate(indicatorTemplateDirectory() / "last-session.vct");

        // Initial compute.
        m_chart->updateIndicators();
        m_chart->commitIndicators();

#if defined(VC_ENABLE_ENGINE_HOST_BRIDGE)
        m_hostBridge = std::make_unique<DesktopHostBridge>();
        m_hostBridge->start();
#endif

        log::info("VenomCandle ready: %zu historical candles, %s timeframe",
                  m_chart->series().size(),
                  m_config.chart.timeframe.toString().c_str());
        return true;
    } catch (const std::exception& error) {
        log::error("Initialization failed: %s", error.what());
        return false;
    }
}

int Application::run()
{
    using Clock = std::chrono::steady_clock;

    // Let Vulkan, swapchain, chart pipelines, fonts, and initial chart state
    // finish before exposing the window. This avoids presenting the OS's
    // unpainted white client area during the expensive first frame.
    if (m_window) m_window->show();

    Clock::time_point previous = Clock::now();
    while (m_running) {
        const Clock::time_point frameStart = Clock::now();
        double deltaSeconds = std::chrono::duration<double>(frameStart - previous).count();
        previous = frameStart;
        deltaSeconds = std::min(deltaSeconds, 0.1);

        handleEvents();
        if (!m_running) {
            break;
        }
        if (m_replayWindow) {
            if (!m_replayWindow->running()) {
                m_replayWindow.reset();
            } else {
                m_replayWindow->runFrame(deltaSeconds);
                if (!m_replayWindow->running()) m_replayWindow.reset();
            }
        }
        runFrame(deltaSeconds);
        if (m_pendingReplaySnapshot) createReplayWindow();
    }

    return 0;
}

bool Application::runFrame(double deltaSeconds)
{
    if (m_activeChart) {
        const auto& instrument = m_activeChart->activeInstrument();
        const std::string symbol = instrument.symbol.empty() ? m_activeChart->config().symbol : instrument.symbol;
        if (!symbol.empty() && symbol != m_lastEarningsSymbol) {
            m_lastEarningsSymbol = symbol;
            m_earningsMonitor.request(symbol);
        }
    }
    for (auto& completed : m_earningsMonitor.takeCompleted()) {
        m_earningsResultSymbol = std::move(completed.symbol);
        m_earningsEvents = std::move(completed.events);
    }
    using Clock = std::chrono::steady_clock;
    const Clock::time_point frameStart = Clock::now();
        int width = 0;
        int height = 0;
        m_window->pixelSize(width, height);
        if (width <= 0 || height <= 0 || m_window->minimized()) {
            SDL_Delay(10);
            return m_running;
        }

        if (static_cast<std::uint32_t>(width) != m_swapchain->extent().width
            || static_cast<std::uint32_t>(height) != m_swapchain->extent().height) {
            recreateSwapchain();
            if (!m_swapchain || m_swapchain->extent().width == 0) {
                return m_running;
            }
        }

        if (m_feed) {
            m_feed->update(*m_chart, deltaSeconds);
        }
#if defined(VC_ENABLE_ENGINE_HOST_BRIDGE)
        processHostCommands();
        std::deque<PendingHostTick> hostTicks;
        {
            std::lock_guard lock(m_hostTicksMutex);
            hostTicks.swap(m_pendingHostTicks);
        }
        for (const auto& pending : hostTicks) {
            if (!pending.active->load(std::memory_order_acquire)) continue;
            if (Chart* chart = m_charts.find(pending.chartId)) chart->submitTick(pending.tick);
        }
#endif
        m_charts.processPendingData();

        // Materialize one independent Chart and renderer for each visible slot.
        const auto& configuredPanels = m_layoutManager.panels();
        for (std::size_t i = 0; i < m_layoutManager.visiblePanelCount(); ++i) {
            const auto& panel = configuredPanels[i];
            Chart* chart = m_charts.find(panel.chartId);
            if (!chart) {
                chart = &m_charts.createChart(panel.chartId, m_config.chart);
                chart->addInstruments(m_chart->instruments().all());
                chart->setMarketDepthHistoryDirectory(m_assetRoot / "data" / "liquidity");
                for (const auto& registration : m_chart->indicatorRegistry().all())
                    chart->indicatorRegistry().registerIndicator(registration.name, registration.kind, registration.addToChart);
                chart->setFootprintSettings(m_config.style.footprintMaxLevels,
                    m_config.style.footprintMinLevelTicks, m_config.style.footprintMaxLevelTicks);
                chart->setMarketDataSource(m_marketDataSource);
            }
            if (panel.type == ChartPanelType::Price) ensurePriceChartRenderer(*chart);
        }
        m_layoutManager.arrange(Rect{0.0, 0.0, static_cast<double>(width), static_cast<double>(height)});
        const ChartLayout globalUiLayout = computeChartLayout(width, height, m_config.style, {}, true,
            m_hostShowMenuBar, m_hostShowDrawingToolbar);
        std::vector<ChartLayout> panelLayouts;
        panelLayouts.reserve(m_layoutManager.visiblePanelCount());
        for (std::size_t i = 0; i < m_layoutManager.visiblePanelCount(); ++i) {
            const auto& panel = configuredPanels[i];
            Chart* chart = m_charts.find(panel.chartId);
            const double topInset = panel.bounds.y < globalUiLayout.header.h
                ? std::min(globalUiLayout.header.h - panel.bounds.y, panel.bounds.h) : 0.0;
            const double leftInset = panel.bounds.x < globalUiLayout.toolBar.w
                ? std::min(globalUiLayout.toolBar.w - panel.bounds.x, panel.bounds.w) : 0.0;
            ChartLayout itemLayout = computeChartLayout(panel.bounds.w - leftInset, panel.bounds.h - topInset, m_config.style,
                chart && panel.type == ChartPanelType::Price
                    ? std::span<const IndicatorPane>(chart->panes())
                    : std::span<const IndicatorPane>{}, false);
            if (chart && panel.type == ChartPanelType::Price) {
                bool removedPane = false;
                for (std::size_t paneIndex = chart->panes().size(); paneIndex-- > 0;) {
                    const auto& pane = chart->panes()[paneIndex];
                    if (!pane.visible || paneIndex >= itemLayout.panes.size()
                        || !itemLayout.panes[paneIndex].plot.empty()) continue;
                    log::warn("Removing pane '%.*s' because it does not fit in chart panel '%s'",
                              static_cast<int>(pane.name().size()), pane.name().data(), panel.id.c_str());
                    chart->removePane(paneIndex);
                    removedPane = true;
                }
                if (removedPane) {
                    itemLayout = computeChartLayout(panel.bounds.w - leftInset, panel.bounds.h - topInset,
                        m_config.style, std::span<const IndicatorPane>(chart->panes()), false);
                }
            }
            offsetLayout(itemLayout, panel.bounds.x + leftInset, panel.bounds.y + topInset);
            itemLayout.bounds = panel.bounds;
            itemLayout.width = width;
            itemLayout.height = height;
            if (chart && panel.type == ChartPanelType::Price) chart->setPlotRect(itemLayout.plot);
            panelLayouts.push_back(std::move(itemLayout));
        }
        const ChartLayout layout = panelLayouts.empty()
            ? computeChartLayout(width, height, m_config.style, m_chart->panes()) : panelLayouts.front();
        for (auto& chartPtr : m_charts.charts()) {
            Chart& chart = *chartPtr;
            chart.updateScale();
            const bool needsFootprints = m_config.style.footprintEnabled
                || std::any_of(chart.overlays().begin(), chart.overlays().end(),
                    [](const auto& overlay) { return overlay->usesFootprints(); });
            if (needsFootprints && !chart.series().empty()) {
                const auto range = chart.viewport().visibleBaseRange(chart.series().size());
                chart.requestHistoricalFootprints(range.first, range.second);
            }
        }

        if (!m_frameRenderer->beginFrame()) {
            recreateSwapchain();
            return m_running;
        }

        m_frameRenderer->beginUiFrame();
        const InputState input = InputState::capture();
        std::size_t activeIndex = panelLayouts.size();
        const bool clickIsInChartArea = input.mouseX >= globalUiLayout.toolBar.right()
            && input.mouseY >= globalUiLayout.header.bottom();
        const bool leftPress = input.mouseClicked[0]
            || (input.mouseDown[0] && !m_leftMouseWasDown);
        m_leftMouseWasDown = input.mouseDown[0];
        const Rect layoutContent{0.0, 0.0, static_cast<double>(width), static_cast<double>(height)};
        const auto verticalSplittersForFrame = m_layoutManager.verticalSplitters(layoutContent);
        const auto horizontalSplittersForFrame = m_layoutManager.horizontalSplitters(layoutContent);
        const int hoveredVerticalSplitter = m_layoutManager.hoveredVerticalSplitter(
            input.mouseX, input.mouseY, layoutContent);
        const int hoveredHorizontalSplitter = m_layoutManager.hoveredHorizontalSplitter(
            input.mouseX, input.mouseY, layoutContent);
        const bool mayHandleSplitter = !input.wantsMouse
            || m_layoutManager.draggingVerticalSplitter()
            || m_layoutManager.draggingHorizontalSplitter();
        bool verticalSplitterInteraction = false;
        bool horizontalSplitterInteraction = false;
        if (m_layoutManager.draggingVerticalSplitter()
            || (!m_layoutManager.draggingHorizontalSplitter() && hoveredVerticalSplitter >= 0)) {
            verticalSplitterInteraction = mayHandleSplitter
                && m_layoutManager.handleVerticalSplitter(input.mouseX, input.mouseY, leftPress,
                    input.mouseDown[0], input.mouseReleased[0], layoutContent);
        } else {
            horizontalSplitterInteraction = mayHandleSplitter
                && m_layoutManager.handleHorizontalSplitter(input.mouseX, input.mouseY, leftPress,
                    input.mouseDown[0], input.mouseReleased[0], layoutContent);
        }
        const bool splitterInteraction = verticalSplitterInteraction || horizontalSplitterInteraction;
        const int highlightedVerticalSplitter = m_layoutManager.draggingVerticalSplitter()
            ? m_layoutManager.activeVerticalSplitterId()
            : (verticalSplitterInteraction ? hoveredVerticalSplitter : -1);
        const int highlightedHorizontalSplitter = m_layoutManager.draggingHorizontalSplitter()
            ? m_layoutManager.activeHorizontalSplitterId()
            : (horizontalSplitterInteraction ? hoveredHorizontalSplitter : -1);
        if (splitterInteraction) {
            ImGui::SetMouseCursor(verticalSplitterInteraction
                ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_ResizeNS);
            if (!m_layoutManager.draggingVerticalSplitter() && !m_layoutManager.draggingHorizontalSplitter())
                ImGui::SetTooltip("Drag to resize chart panels");
        }
        // Tool windows can occupy a chart pane and capture the click through
        // ImGui. The pane underneath still needs focus so later toolbar
        // changes target its chart. Keep global dropdowns/search results from
        // stealing focus from the pane behind them.
        const bool globalPopupOpen = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup);
        const bool clickIsInGlobalUi = input.wantsMouse
            && (globalPopupOpen || m_headerBar.instrumentSearchOpen());
        if (leftPress && !splitterInteraction && clickIsInChartArea && !clickIsInGlobalUi) {
            for (std::size_t i = panelLayouts.size(); i-- > 0;) {
                if (i >= configuredPanels.size() || configuredPanels[i].type != ChartPanelType::Price
                    || !panelLayouts[i].bounds.contains(input.mouseX, input.mouseY)) continue;
                m_selectedPanelId = configuredPanels[i].id;
                m_lastChartId = configuredPanels[i].chartId;
                if (Chart* selected = m_charts.find(configuredPanels[i].chartId)) {
                    if (selected != m_activeChart) {
                        const std::string& symbol = selected->activeInstrument().symbol.empty()
                            ? selected->config().symbol : selected->activeInstrument().symbol;
                        m_headerBar.setActiveSymbol(symbol);
                    }
                    m_activeChart = selected;
                    log::info("Selected chart '%s' (%s)", configuredPanels[i].id.c_str(),
                              selected->config().symbol.c_str());
                }
                break;
            }
        }
        for (std::size_t i = 0; i < configuredPanels.size() && i < panelLayouts.size(); ++i) {
            if (configuredPanels[i].type == ChartPanelType::Price
                && configuredPanels[i].id == m_selectedPanelId) {
                activeIndex = i;
                break;
            }
        }
        if (activeIndex == panelLayouts.size()) {
            for (std::size_t i = 0; i < configuredPanels.size() && i < panelLayouts.size(); ++i) {
                if (configuredPanels[i].type != ChartPanelType::Price) continue;
                activeIndex = i;
                m_selectedPanelId = configuredPanels[i].id;
                m_lastChartId = configuredPanels[i].chartId;
                m_activeChart = m_charts.find(configuredPanels[i].chartId);
                if (m_activeChart) {
                    const std::string& symbol = m_activeChart->activeInstrument().symbol.empty()
                        ? m_activeChart->config().symbol : m_activeChart->activeInstrument().symbol;
                    m_headerBar.setActiveSymbol(symbol);
                }
                break;
            }
        }
        const bool hasPricePanels = activeIndex < panelLayouts.size();
        m_activeChart = hasPricePanels ? m_charts.find(configuredPanels[activeIndex].chartId) : m_chart;
        ChartLayout fallbackActiveLayout;
        if (!hasPricePanels)
            fallbackActiveLayout = computeChartLayout(width, height, m_config.style, m_chart->panes());
        const ChartLayout& activeLayout = hasPricePanels ? panelLayouts[activeIndex] : fallbackActiveLayout;
#if defined(VC_ENABLE_ENGINE_HOST_BRIDGE)
        const std::string activeDrawingChartId = hasPricePanels
            ? configuredPanels[activeIndex].chartId : std::string("main");
        auto& activeDrawings = m_hostDrawings.try_emplace(activeDrawingChartId).first->second;
        m_toolManager.setDrawingDocument(activeDrawings);
#endif
        if (hasPricePanels && !splitterInteraction) {
            m_toolManager.processInput(*m_activeChart, activeLayout, input);
            m_interaction.panPriceWithHeldWheel(*m_activeChart, activeLayout, input);
            if (!m_toolManager.blocksChartInteraction()) m_interaction.update(*m_activeChart, activeLayout, input);
            m_activeChart->updateScale();
        }

        // Schedule each visible price chart once per frame. The previous
        // multi-chart flow also scheduled the active chart in the all-charts
        // pass above, causing two worker tasks to mutate each indicator's
        // pending vectors concurrently.
        for (std::size_t i = 0; i < configuredPanels.size() && i < panelLayouts.size(); ++i) {
            if (configuredPanels[i].type != ChartPanelType::Price) continue;
            if (Chart* chart = m_charts.find(configuredPanels[i].chartId))
                chart->updateIndicators();
        }

        m_frameRenderer->beginChartPass(m_config.style.background);
        for (std::size_t i = 0; i < panelLayouts.size() && i < configuredPanels.size(); ++i) {
            if (configuredPanels[i].type == ChartPanelType::Options) {
                if (Chart* chart = m_charts.find(configuredPanels[i].chartId))
                    m_optionsGraphRenderer.draw(ImGui::GetBackgroundDrawList(), *chart, panelLayouts[i]);
                continue;
            }
            Chart* chart = m_charts.find(configuredPanels[i].chartId);
            if (!chart) continue;
            chart->setTpoEnabled(m_config.style.tpoEnabled);
            auto& renderer = *m_chartRenderers.at(chart);
            renderer.prepare(*chart, panelLayouts[i]);
            renderer.record(m_frameRenderer->commandBuffer(), *chart, panelLayouts[i], m_frameRenderer->frameIndex());
            chart->commitIndicators();
        }

        if (hasPricePanels) {
        for (std::size_t i = 0; i < panelLayouts.size() && i < configuredPanels.size(); ++i) {
            if (configuredPanels[i].type != ChartPanelType::Price) continue;
            Chart* chart = m_charts.find(configuredPanels[i].chartId);
            if (!chart) continue;
            auto& renderer = *m_chartRenderers.at(chart);
            RenderStats panelStats;
            panelStats.totalCandles = chart->series().size();
            const double panelPpc = std::max(chart->viewport().pixelsPerCandle(), 1e-9);
            panelStats.visibleCandles = static_cast<std::size_t>(panelLayouts[i].plot.w / panelPpc);
            panelStats.instances = renderer.instanceCount();
            panelStats.lodLevel = renderer.lodLevel();
            panelStats.fps = m_fps;
            const bool selected = chart == m_activeChart;
            const std::span<const ChartEventTag> resultEvents = selected &&
                earningsLookupSymbol(chart->activeInstrument().symbol.empty()
                    ? chart->config().symbol : chart->activeInstrument().symbol) == m_earningsResultSymbol
                    ? std::span<const ChartEventTag>(m_earningsEvents)
                    : std::span<const ChartEventTag>{};
            const OverlayAction action = m_overlay.draw(*chart, panelLayouts[i], m_config, panelStats,
                                                        resultEvents, selected);
            renderer.drawFootprint(*chart, panelLayouts[i]);
            if (selected && action.openSettings) m_settings.open();
            if (selected && action.resetView) chart->resetView();
        }

        // Indicator overlays and panes (ImGui draw list → Vulkan batched).
        ImDrawList* bg = ImGui::GetBackgroundDrawList();
        for (const auto& splitter : verticalSplittersForFrame) {
            const bool highlighted = verticalSplitterInteraction
                && splitter.id == highlightedVerticalSplitter;
            const float halfWidth = highlighted ? 2.5f : 1.0f;
            const ImU32 splitterColor = highlighted
                ? IM_COL32(88, 153, 232, 245) : IM_COL32(73, 77, 85, 185);
            bg->AddRectFilled(
                {static_cast<float>(splitter.x) - halfWidth, static_cast<float>(splitter.top)},
                {static_cast<float>(splitter.x) + halfWidth, static_cast<float>(splitter.bottom)},
                splitterColor);
        }
        for (const auto& splitter : horizontalSplittersForFrame) {
            const bool highlighted = horizontalSplitterInteraction
                && splitter.id == highlightedHorizontalSplitter;
            const float halfHeight = highlighted ? 2.5f : 1.0f;
            const ImU32 splitterColor = highlighted
                ? IM_COL32(88, 153, 232, 245) : IM_COL32(73, 77, 85, 185);
            bg->AddRectFilled(
                {static_cast<float>(splitter.left), static_cast<float>(splitter.y) - halfHeight},
                {static_cast<float>(splitter.right), static_cast<float>(splitter.y) + halfHeight},
                splitterColor);
        }
        for (std::size_t i = 0; i < panelLayouts.size() && i < configuredPanels.size(); ++i) {
            if (configuredPanels[i].type == ChartPanelType::Options) continue;
            if (Chart* chart = m_charts.find(configuredPanels[i].chartId)) {
                m_indicatorRenderer.drawOverlays(bg, *chart, panelLayouts[i]);
                m_indicatorRenderer.drawPanes(bg, *chart, panelLayouts[i], m_config.style);
            }
        }
        if (activeIndex < panelLayouts.size()) {
            const Rect& selectedBounds = panelLayouts[activeIndex].bounds;
            bg->AddRect({static_cast<float>(selectedBounds.x + 1.0), static_cast<float>(selectedBounds.y + 1.0)},
                        {static_cast<float>(selectedBounds.right() - 1.0),
                         static_cast<float>(selectedBounds.bottom() - 1.0)},
                        IM_COL32(86, 155, 232, 210), 0.0f, 0, 2.0f);
        }
        auto& activeTools = m_toolManager;
        activeTools.draw(bg, *m_activeChart, activeLayout);

        // Indicator legend (top-left): name, value, ⚙, ✕
        const LegendAction legendAction = m_indicatorLegend.draw(*m_activeChart, activeLayout);
        // Apply removals in reverse order so indices remain valid.
        for (std::size_t idx : legendAction.removeOverlays) {
            m_activeChart->removeOverlay(idx);
        }
        for (const auto& [paneIdx, indicatorIdx] : legendAction.removePaneIndicators) {
            m_activeChart->removePaneIndicator(paneIdx, indicatorIdx);
        }

        if (m_hostShowDrawingToolbar) m_chartToolBar.draw(globalUiLayout, activeTools);

        bool showTimeAndSalesHere = std::find(m_timeAndSalesPanelIds.begin(), m_timeAndSalesPanelIds.end(),
            m_selectedPanelId) != m_timeAndSalesPanelIds.end();
        bool showDOMHere = std::find(m_domPanelIds.begin(), m_domPanelIds.end(),
            m_selectedPanelId) != m_domPanelIds.end();
        bool showOptionsChainHere = std::find(m_optionsChainPanelIds.begin(), m_optionsChainPanelIds.end(),
            m_selectedPanelId) != m_optionsChainPanelIds.end();
        bool showStraddleChartHere = std::find(m_straddleChartPanelIds.begin(), m_straddleChartPanelIds.end(),
            m_selectedPanelId) != m_straddleChartPanelIds.end();
        bool showVannaCharmHere = std::find(m_vannaCharmPanelIds.begin(), m_vannaCharmPanelIds.end(),
            m_selectedPanelId) != m_vannaCharmPanelIds.end();
        bool showOptionHeatmapHere = std::find(m_optionHeatmapPanelIds.begin(), m_optionHeatmapPanelIds.end(),
            m_selectedPanelId) != m_optionHeatmapPanelIds.end();
        bool showOptionsFlowHere = std::find(m_optionsFlowPanelIds.begin(), m_optionsFlowPanelIds.end(),
            m_selectedPanelId) != m_optionsFlowPanelIds.end();
        const bool wasShowingTimeAndSalesHere = showTimeAndSalesHere;
        const bool wasShowingDOMHere = showDOMHere;
        const bool wasShowingOptionsChainHere = showOptionsChainHere;
        const bool wasShowingStraddleChartHere = showStraddleChartHere;
        const bool wasShowingVannaCharmHere = showVannaCharmHere;
        const bool wasShowingOptionHeatmapHere = showOptionHeatmapHere;
        const bool wasShowingOptionsFlowHere = showOptionsFlowHere;
        ChartHeaderAction headerAction;
        if (m_hostShowMenuBar) headerAction = m_headerBar.draw(
            globalUiLayout, m_activeChart->instruments(), m_activeChart->indicatorRegistry(),
            m_activeChart->activeInstrument(), m_activeChart->config().timeframe,
            m_config.style.footprintEnabled,
            m_config.style.clusterEnabled,
            m_config.style.tpoEnabled,
            m_showTradingBuddy,
            showDOMHere, m_newDOMWindows,
            showTimeAndSalesHere, m_newTimeAndSalesWindows,
            true, showOptionsChainHere,
            m_newOptionsChainWindows,
            showStraddleChartHere, m_newStraddleChartWindows,
            showVannaCharmHere, m_newVannaCharmWindows,
            showOptionHeatmapHere, m_newOptionHeatmapWindows,
            showOptionsFlowHere, m_newOptionsFlowWindows,
            m_frameRenderer->logoTexture(), m_activeChart->marketLoading(), m_activeChart->marketError(),
            true, true, m_window ? m_window->handle() : nullptr);
        if (headerAction.toggleTradingBuddy) m_showTradingBuddy = !m_showTradingBuddy;
        if (m_showTradingBuddy) {
            const float buddyWidth = std::min(370.0f, static_cast<float>(width));
            const float buddyTop = static_cast<float>(globalUiLayout.header.bottom());
            const float buddyHeight = std::max(180.0f, static_cast<float>(height) - buddyTop);
            const float buddyX = std::max(0.0f, static_cast<float>(width) - buddyWidth);
            m_tradingBuddy.draw(buddyX, buddyTop, buddyWidth,
                                buddyHeight, m_showTradingBuddy);
            if (auto generated = m_tradingBuddy.takeGeneratedIndicator(); generated && generated->program) {
                const std::string& name = generated->name;
                auto& overlays = m_activeChart->overlays();
                for (std::size_t i = overlays.size(); i-- > 0;) {
                    const auto* existing = dynamic_cast<const PineScriptOverlayIndicator*>(overlays[i].get());
                    if (existing && existing->name() == name) m_activeChart->removeOverlay(i);
                }
                auto& panes = m_activeChart->panes();
                for (std::size_t paneIndex = panes.size(); paneIndex-- > 0;) {
                    while (paneIndex < panes.size()) {
                        const auto indicators = panes[paneIndex].indicators();
                        bool removed = false;
                        for (std::size_t indicatorIndex = indicators.size(); indicatorIndex-- > 0;) {
                            const auto* existing = dynamic_cast<const PineScriptPaneIndicator*>(indicators[indicatorIndex].get());
                            if (!existing || existing->name() != name) continue;
                            m_activeChart->removePaneIndicator(paneIndex, indicatorIndex);
                            removed = true;
                            break;
                        }
                        if (!removed) break;
                    }
                }
                if (pineProgramUsesOverlay(*generated->program))
                    m_activeChart->addOverlay<PineScriptOverlayIndicator>(generated->program, name).setTemplateScript(generated->source);
                else
                    findOrCreatePane(*m_activeChart, name).addIndicator<PineScriptPaneIndicator>(generated->program, name).setTemplateScript(generated->source);
                m_activeChart->updateIndicators();
                m_activeChart->commitIndicators();
                m_tradingBuddy.indicatorAdded(std::move(*generated));
            }
        }
        if (headerAction.openPineEditor) {
            if (m_pineScriptName[0] == '\0')
                std::snprintf(m_pineScriptName.data(), m_pineScriptName.size(), "%s", "Order Flow Delta");
            if (m_pineSource[0] == '\0') {
                constexpr std::string_view starter =
                    "//@version=6\n"
                    "indicator(\"Order Flow Delta\", overlay = false)\n\n"
                    "plot(delta, \"Footprint Delta\", style = plot.style_histogram, "
                    "color = delta >= 0 ? color.green : color.red)\n"
                    "plot(ta.sma(delta, 20), \"Delta Average\", color = color.blue)\n";
                std::copy(starter.begin(), starter.end(), m_pineSource.begin());
            }
            m_showPineEditor = true;
        }
        if (m_showPineEditor) {
            ImGui::SetNextWindowSize({820.0f, 620.0f}, ImGuiCond_FirstUseEver);
            ImGui::SetNextWindowSizeConstraints({700.0f, 480.0f},
                                                {FLT_MAX, FLT_MAX});
            if (ImGui::Begin("Pine Script Editor", &m_showPineEditor)) {
                ImGui::TextDisabled("SCRIPT NAME");
                ImGui::SetNextItemWidth(-1.0f);
                ImGui::InputTextWithHint("##pine_script_name", "My Order Flow Indicator",
                                         m_pineScriptName.data(), m_pineScriptName.size());
                ImGui::Text("Script");
                const float editorHeight = std::max(
                    180.0f, ImGui::GetContentRegionAvail().y
                        - ImGui::GetFrameHeightWithSpacing() - 34.0f);
                const bool sourceChanged = ImGui::InputTextMultiline(
                    "##pine_source", m_pineSource.data(), m_pineSource.size(),
                    {ImGui::GetContentRegionAvail().x, editorHeight},
                    ImGuiInputTextFlags_AllowTabInput | ImGuiInputTextFlags_WordWrap |
                    ImGuiInputTextFlags_CtrlEnterForNewLine);
                if (sourceChanged) {
                    m_pineCompiledProgram.reset();
                    m_pineCompileMessage.clear();
                }
                ImGui::Separator();
                if (ImGui::Button("Compile", {112.0f, 0.0f})) {
                    m_pineCompiledProgram.reset();
                    try {
                        const std::string scriptName = m_pineScriptName[0] == '\0'
                            ? "Pine Script" : m_pineScriptName.data();
                        pine::CompileResult result = pine::compile(m_pineSource.data(), scriptName);
                        if (result.ok()) {
                            m_pineCompiledProgram = std::move(result.program);
                            m_pineCompileMessage = "Compiled successfully";
                        } else {
                            std::ostringstream diagnostics;
                            result.diagnostics.print(diagnostics);
                            m_pineCompileMessage = diagnostics.str();
                            if (m_pineCompileMessage.empty())
                                m_pineCompileMessage = "Compilation failed; check the script syntax.";
                        }
                    } catch (const std::exception& error) {
                        m_pineCompileMessage = std::string("Compilation failed safely: ") + error.what();
                    } catch (...) {
                        m_pineCompileMessage = "Compilation failed safely due to an unknown error.";
                    }
                }
                ImGui::SameLine();
                ImGui::BeginDisabled(!m_pineCompiledProgram);
                if (ImGui::Button("Add on Chart", {132.0f, 0.0f})) {
                    const std::string paneName = m_pineScriptName[0] == '\0'
                        ? "Pine Script" : m_pineScriptName.data();
                    // Re-adding an edited script replaces its previous Pine
                    // instance instead of leaving stale plots on the chart.
                    auto& existingOverlays = m_activeChart->overlays();
                    for (std::size_t i = existingOverlays.size(); i-- > 0;) {
                        const auto* pineOverlay = dynamic_cast<const PineScriptOverlayIndicator*>(
                            existingOverlays[i].get());
                        if (pineOverlay && pineOverlay->name() == paneName)
                            m_activeChart->removeOverlay(i);
                    }
                    auto& existingPanes = m_activeChart->panes();
                    for (std::size_t paneIndex = existingPanes.size(); paneIndex-- > 0;) {
                        while (paneIndex < existingPanes.size()) {
                            const auto indicators = existingPanes[paneIndex].indicators();
                            bool removed = false;
                            for (std::size_t indicatorIndex = indicators.size(); indicatorIndex-- > 0;) {
                                const auto* pinePane = dynamic_cast<const PineScriptPaneIndicator*>(
                                    indicators[indicatorIndex].get());
                                if (!pinePane || pinePane->name() != paneName) continue;
                                m_activeChart->removePaneIndicator(paneIndex, indicatorIndex);
                                removed = true;
                                break;
                            }
                            if (!removed) break;
                        }
                    }
                    if (pineProgramUsesOverlay(*m_pineCompiledProgram)) {
                        m_activeChart->addOverlay<PineScriptOverlayIndicator>(m_pineCompiledProgram,
                                                                             paneName).setTemplateScript(m_pineSource.data());
                    } else {
                        findOrCreatePane(*m_activeChart, paneName)
                            .addIndicator<PineScriptPaneIndicator>(m_pineCompiledProgram, paneName).setTemplateScript(m_pineSource.data());
                    }
                    m_activeChart->updateIndicators();
                    m_activeChart->commitIndicators();
                    m_showPineEditor = false;
                }
                ImGui::EndDisabled();
                if (!m_pineCompileMessage.empty()) {
                    ImGui::Separator();
                    ImGui::TextColored(m_pineCompiledProgram ? ImVec4{0.35f, 0.85f, 0.55f, 1.0f}
                                                              : ImVec4{0.95f, 0.42f, 0.38f, 1.0f},
                                       "%s", m_pineCompileMessage.c_str());
                }
            }
            ImGui::End();
        }
        if (headerAction.replayRequested) launchReplayWindow();
        if (headerAction.closeWindowRequested) m_running = false;
        const auto applyPaneTool = [&](bool wasSelected, bool selected, bool& showing,
                                       std::vector<std::string>& assignedPanels) {
            if (wasSelected == selected) return;
            if (selected) {
                showing = true;
                if (std::find(assignedPanels.begin(), assignedPanels.end(), m_selectedPanelId)
                    == assignedPanels.end()) assignedPanels.push_back(m_selectedPanelId);
            } else {
                std::erase(assignedPanels, m_selectedPanelId);
                showing = !assignedPanels.empty();
            }
        };
        applyPaneTool(wasShowingTimeAndSalesHere, showTimeAndSalesHere,
                      m_showTimeAndSales, m_timeAndSalesPanelIds);
        applyPaneTool(wasShowingDOMHere, showDOMHere, m_showDOM, m_domPanelIds);
        applyPaneTool(wasShowingOptionsChainHere, showOptionsChainHere,
                      m_showOptionsChain, m_optionsChainPanelIds);
        applyPaneTool(wasShowingStraddleChartHere, showStraddleChartHere,
                      m_showStraddleChart, m_straddleChartPanelIds);
        applyPaneTool(wasShowingVannaCharmHere, showVannaCharmHere,
                      m_showVannaCharm, m_vannaCharmPanelIds);
        applyPaneTool(wasShowingOptionHeatmapHere, showOptionHeatmapHere,
                      m_showOptionHeatmap, m_optionHeatmapPanelIds);
        applyPaneTool(wasShowingOptionsFlowHere, showOptionsFlowHere,
                      m_showOptionsFlow, m_optionsFlowPanelIds);
        if (headerAction.layoutPreset) m_layoutManager.setPreset(*headerAction.layoutPreset);
        if (headerAction.restoreChart) {
            // Returning to Chart only dismisses the embedded tool assigned to
            // the selected panel. Other panels keep their current contents.
            std::erase(m_domPanelIds, m_selectedPanelId);
            std::erase(m_timeAndSalesPanelIds, m_selectedPanelId);
            std::erase(m_optionsChainPanelIds, m_selectedPanelId);
            std::erase(m_straddleChartPanelIds, m_selectedPanelId);
            std::erase(m_vannaCharmPanelIds, m_selectedPanelId);
            std::erase(m_optionHeatmapPanelIds, m_selectedPanelId);
            std::erase(m_optionsFlowPanelIds, m_selectedPanelId);
            m_showDOM = !m_domPanelIds.empty();
            m_showTimeAndSales = !m_timeAndSalesPanelIds.empty();
            m_showOptionsChain = !m_optionsChainPanelIds.empty();
            m_showStraddleChart = !m_straddleChartPanelIds.empty();
            m_showVannaCharm = !m_vannaCharmPanelIds.empty();
            m_showOptionHeatmap = !m_optionHeatmapPanelIds.empty();
            m_showOptionsFlow = !m_optionsFlowPanelIds.empty();

            LayoutManager::Panel* restorePanel = m_layoutManager.find(m_selectedPanelId);
            if (!restorePanel || !restorePanel->visible) {
                const auto found = std::find_if(configuredPanels.begin(), configuredPanels.end(),
                    [](const LayoutManager::Panel& panel) { return panel.visible; });
                if (found != configuredPanels.end()) restorePanel = m_layoutManager.find(found->id);
            }
            if (!restorePanel && !m_layoutManager.panels().empty())
                restorePanel = m_layoutManager.find(m_layoutManager.panels().front().id);
            if (restorePanel) {
                std::string chartId = restorePanel->chartId;
                if (!m_charts.find(chartId)) chartId = m_lastChartId;
                if (!m_charts.find(chartId)) chartId = "main";
                if (!m_charts.find(chartId) && m_activeChart) chartId = m_selectedPanelId;
                if (m_charts.find(chartId)) restorePanel->chartId = chartId;
                m_layoutManager.setPanelType(restorePanel->id, ChartPanelType::Price);
                m_selectedPanelId = restorePanel->id;
                if (Chart* restored = m_charts.find(chartId)) {
                    m_activeChart = restored;
                    m_lastChartId = chartId;
                    m_headerBar.setActiveSymbol(restored->activeInstrument().symbol.empty()
                        ? restored->config().symbol : restored->activeInstrument().symbol);
                }
            }
        }
        if (headerAction.footprintEnabled) {
            m_config.style.footprintEnabled = *headerAction.footprintEnabled;
        }
        if (headerAction.clusterEnabled) m_config.style.clusterEnabled = *headerAction.clusterEnabled;
        if (headerAction.tpoEnabled) m_config.style.tpoEnabled = *headerAction.tpoEnabled;
        if (headerAction.footprintEnabled || headerAction.clusterEnabled || headerAction.tpoEnabled) {
            m_activeChart->setFootprintSettings(m_config.style.footprintMaxLevels,
                m_config.style.footprintMinLevelTicks, m_config.style.footprintMaxLevelTicks);
            for (auto& [chart, renderer] : m_chartRenderers) { (void)chart; renderer->updateStyle(m_config.style); }
        }
        if (headerAction.indicatorName) {
            log::info("Application received FX selection: '%s'", headerAction.indicatorName->c_str());
            if (!m_activeChart->addRegisteredIndicator(*headerAction.indicatorName))
                log::warn("Indicator selection was not registered: %s", headerAction.indicatorName->c_str());
        }
        if (headerAction.indicatorAutoRestore) setIndicatorAutoRestore(*headerAction.indicatorAutoRestore);
        if (headerAction.saveIndicatorTemplate) {
            const auto& name = *headerAction.saveIndicatorTemplate;
            if (validIndicatorTemplateName(name) && !m_activeChart->saveIndicatorTemplate(indicatorTemplateDirectory() / (name + ".vct")))
                log::warn("Could not save indicator template");
        }
        if (headerAction.loadIndicatorTemplate) {
            const auto& name = *headerAction.loadIndicatorTemplate;
            if (validIndicatorTemplateName(name)) m_activeChart->commitIndicators();
            if (validIndicatorTemplateName(name) && !m_activeChart->loadIndicatorTemplate(indicatorTemplateDirectory() / (name + ".vct")))
                log::warn("Could not load indicator template");
        }
        if (headerAction.instrument && m_activeChart->marketDataSource()) {
            log::info("Changing symbol on panel '%s': %s -> %s",
                      m_selectedPanelId.c_str(), m_activeChart->config().symbol.c_str(),
                      headerAction.instrument->symbol.c_str());
            if (m_activeChart->setMarket(*headerAction.instrument, *m_activeChart->marketDataSource())) {
                if (m_activeChart == m_chart) m_config.chart.symbol = headerAction.instrument->symbol;
                if (m_activeChart == m_chart) m_feed.reset();
            }
        }
        if (headerAction.timeframeChanged) {
            m_config.chart.timeframe = headerAction.timeframe;
            if (m_feed && !m_activeChart->marketDataSource())
                m_feed->resetTimeframe(headerAction.timeframe, *m_activeChart);
            else
                m_activeChart->setTimeframe(headerAction.timeframe);
            m_activeChart->updateIndicators();
            m_activeChart->commitIndicators();
        }

        while (m_newTimeAndSalesWindows > 0) {
            m_floatingTimeAndSales.emplace_back(m_nextTimeAndSalesWindowId++, m_activeChart);
            --m_newTimeAndSalesWindows;
        }
        while (m_newDOMWindows > 0) {
            m_floatingDOMWindows.emplace_back(m_nextDOMWindowId++, m_activeChart);
            --m_newDOMWindows;
        }
        const auto toolAssignedTo = [](const std::vector<std::string>& panelIds, const std::string& panelId) {
            return std::find(panelIds.begin(), panelIds.end(), panelId) != panelIds.end();
        };
        if (m_showDOM) {
            for (std::size_t i = 0; i < configuredPanels.size() && i < panelLayouts.size(); ++i) {
                const auto& panel = configuredPanels[i];
                if (panel.type != ChartPanelType::Price || !toolAssignedTo(m_domPanelIds, panel.id)) continue;
                if (Chart* targetChart = m_charts.find(panel.chartId)) {
                    const Rect& b = panelLayouts[i].bounds;
                    const double left = std::max(b.x, globalUiLayout.toolBar.right());
                    const double top = std::max(b.y, globalUiLayout.header.bottom());
                    const Rect bounds{left, top, std::max(0.0, b.right() - left), std::max(0.0, b.bottom() - top)};
                    ImGui::PushID(panel.id.c_str());
                    m_domWindows.try_emplace(panel.id).first->second.draw(
                        *targetChart, m_showDOM, &bounds, panel.id);
                    ImGui::PopID();
                }
            }
        }
        if (m_showTimeAndSales) {
            for (std::size_t i = 0; i < configuredPanels.size() && i < panelLayouts.size(); ++i) {
                const auto& panel = configuredPanels[i];
                if (panel.type != ChartPanelType::Price || !toolAssignedTo(m_timeAndSalesPanelIds, panel.id)) continue;
                if (Chart* targetChart = m_charts.find(panel.chartId)) {
                    const Rect& selectedPanel = panelLayouts[i].bounds;
                    const double left = std::max(selectedPanel.x, globalUiLayout.toolBar.right());
                    const double top = std::max(selectedPanel.y, globalUiLayout.header.bottom());
                    const Rect embeddedToolBounds{left, top,
                        std::max(0.0, selectedPanel.right() - left),
                        std::max(0.0, selectedPanel.bottom() - top)};
                    ImGui::PushID(panel.id.c_str());
                    m_timeAndSalesWindows.try_emplace(panel.id).first->second.draw(
                        *targetChart, m_frameRenderer->logoTexture(), m_showTimeAndSales,
                        &embeddedToolBounds, m_config.ui.timezoneOffsetMinutes, panel.id);
                    ImGui::PopID();
                }
            }
        }
        if (m_usingBuiltinMarketSource)
            m_demoOptionChainBroker.update(*m_activeChart, deltaSeconds);
        for (std::size_t i = 0; i < configuredPanels.size() && i < panelLayouts.size(); ++i) {
            const auto& panel = configuredPanels[i];
            if (panel.type != ChartPanelType::Price || !toolAssignedTo(m_optionsChainPanelIds, panel.id)) continue;
            if (Chart* targetChart = m_charts.find(panel.chartId)) {
                const Rect& selectedPanel = panelLayouts[i].bounds;
                const double left = std::max(selectedPanel.x, globalUiLayout.toolBar.right());
                const double top = std::max(selectedPanel.y, globalUiLayout.header.bottom());
                const Rect embeddedToolBounds{left, top,
                    std::max(0.0, selectedPanel.right() - left),
                    std::max(0.0, selectedPanel.bottom() - top)};
                ImGui::PushID(panel.id.c_str());
                m_optionsChainWindows.try_emplace(panel.id).first->second.draw(
                    *targetChart, targetChart->instruments(), m_showOptionsChain,
                    &embeddedToolBounds, panel.id);
                ImGui::PopID();
            }
        }
        while (m_newOptionsChainWindows > 0) {
            m_floatingOptionsChains.emplace_back(m_nextOptionsChainWindowId++, m_activeChart);
            --m_newOptionsChainWindows;
        }
        {
            for (std::size_t i = 0; i < configuredPanels.size() && i < panelLayouts.size(); ++i) {
                const auto& panel = configuredPanels[i];
                if (panel.type != ChartPanelType::Price || !toolAssignedTo(m_straddleChartPanelIds, panel.id)) continue;
                if (Chart* targetChart = m_charts.find(panel.chartId)) {
                    const Rect& b = panelLayouts[i].bounds;
                    const double left = std::max(b.x, globalUiLayout.toolBar.right());
                    const double top = std::max(b.y, globalUiLayout.header.bottom());
                    const Rect bounds{left, top, std::max(0.0, b.right()-left), std::max(0.0, b.bottom()-top)};
                    ImGui::PushID(panel.id.c_str());
                    m_straddleChartWindows.try_emplace(panel.id).first->second.draw(
                        *targetChart, targetChart->instruments(), m_showStraddleChart, &bounds, panel.id);
                    ImGui::PopID();
                }
            }
        }
        while (m_newStraddleChartWindows > 0) {
            m_floatingStraddleCharts.emplace_back(m_nextStraddleChartWindowId++, m_activeChart);
            --m_newStraddleChartWindows;
        }
        for (auto& instance : m_floatingStraddleCharts)
            if (instance.chart) instance.window.draw(*instance.chart, instance.chart->instruments(), instance.open);
        std::erase_if(m_floatingStraddleCharts, [](const FloatingStraddleChart& instance) { return !instance.open; });
        {
            for (std::size_t i = 0; i < configuredPanels.size() && i < panelLayouts.size(); ++i) {
                const auto& panel = configuredPanels[i];
                if (panel.type != ChartPanelType::Price || !toolAssignedTo(m_vannaCharmPanelIds, panel.id)) continue;
                if (Chart* targetChart = m_charts.find(panel.chartId)) {
                    const Rect& b = panelLayouts[i].bounds;
                    const double left = std::max(b.x, globalUiLayout.toolBar.right());
                    const double top = std::max(b.y, globalUiLayout.header.bottom());
                    const Rect bounds{left, top, std::max(0.0, b.right()-left), std::max(0.0, b.bottom()-top)};
                    ImGui::PushID(panel.id.c_str());
                    m_vannaCharmWindows.try_emplace(panel.id).first->second.draw(
                        *targetChart, targetChart->instruments(), m_showVannaCharm, &bounds, panel.id);
                    ImGui::PopID();
                }
            }
        }
        while (m_newVannaCharmWindows > 0) {
            m_floatingVannaCharmWindows.emplace_back(m_nextVannaCharmWindowId++, m_activeChart);
            --m_newVannaCharmWindows;
        }
        for (auto& instance : m_floatingVannaCharmWindows)
            if (instance.chart) instance.window.draw(*instance.chart, instance.chart->instruments(), instance.open);
        std::erase_if(m_floatingVannaCharmWindows,
            [](const FloatingVannaCharm& instance) { return !instance.open; });
        {
            for (std::size_t i = 0; i < configuredPanels.size() && i < panelLayouts.size(); ++i) {
                const auto& panel = configuredPanels[i];
                if (panel.type != ChartPanelType::Price || !toolAssignedTo(m_optionHeatmapPanelIds, panel.id)) continue;
                if (Chart* targetChart = m_charts.find(panel.chartId)) {
                    const Rect& b = panelLayouts[i].bounds;
                    const double left = std::max(b.x, globalUiLayout.toolBar.right());
                    const double top = std::max(b.y, globalUiLayout.header.bottom());
                    const Rect bounds{left, top, std::max(0.0, b.right()-left), std::max(0.0, b.bottom()-top)};
                    ImGui::PushID(panel.id.c_str());
                    m_optionHeatmapWindows.try_emplace(panel.id).first->second.draw(
                        *targetChart, targetChart->instruments(), m_showOptionHeatmap, &bounds, panel.id);
                    ImGui::PopID();
                }
            }
        }
        {
            for (std::size_t i = 0; i < configuredPanels.size() && i < panelLayouts.size(); ++i) {
                const auto& panel = configuredPanels[i];
                if (panel.type != ChartPanelType::Price || !toolAssignedTo(m_optionsFlowPanelIds, panel.id)) continue;
                if (Chart* targetChart = m_charts.find(panel.chartId)) {
                    const Rect& b = panelLayouts[i].bounds;
                    const double left = std::max(b.x, globalUiLayout.toolBar.right());
                    const double top = std::max(b.y, globalUiLayout.header.bottom());
                    const Rect bounds{left, top, std::max(0.0, b.right()-left), std::max(0.0, b.bottom()-top)};
                    ImGui::PushID(panel.id.c_str());
                    m_optionsFlowWindows.try_emplace(panel.id).first->second.draw(
                        *targetChart, m_showOptionsFlow, &bounds, m_config.ui.timezoneOffsetMinutes, panel.id);
                    ImGui::PopID();
                }
            }
        }
        while (m_newOptionsFlowWindows > 0) {
            m_floatingOptionsFlowWindows.emplace_back(m_nextOptionsFlowWindowId++, m_activeChart);
            --m_newOptionsFlowWindows;
        }
        for (auto& instance : m_floatingOptionsFlowWindows)
            if (instance.chart) instance.window.draw(*instance.chart, instance.open, nullptr,
                                                       m_config.ui.timezoneOffsetMinutes);
        std::erase_if(m_floatingOptionsFlowWindows,
            [](const FloatingOptionsFlow& instance) { return !instance.open; });
        while (m_newOptionHeatmapWindows > 0) {
            m_floatingOptionHeatmapWindows.emplace_back(m_nextOptionHeatmapWindowId++, m_activeChart);
            --m_newOptionHeatmapWindows;
        }
        for (auto& instance : m_floatingOptionHeatmapWindows)
            if (instance.chart) instance.window.draw(*instance.chart, instance.chart->instruments(), instance.open);
        std::erase_if(m_floatingOptionHeatmapWindows,
            [](const FloatingOptionHeatmap& instance) { return !instance.open; });
        for (auto& instance : m_floatingOptionsChains) {
            if (instance.chart)
                instance.window.draw(*instance.chart, instance.chart->instruments(), instance.open);
        }
        std::erase_if(m_floatingOptionsChains,
            [](const FloatingOptionsChain& instance) { return !instance.open; });
        for (auto& instance : m_floatingTimeAndSales) {
            if (instance.chart)
                instance.window.draw(*instance.chart, m_frameRenderer->logoTexture(), instance.open, nullptr,
                                     m_config.ui.timezoneOffsetMinutes);
        }
        std::erase_if(m_floatingTimeAndSales,
            [](const FloatingTimeAndSales& instance) { return !instance.open; });
        for (auto& instance : m_floatingDOMWindows)
            if (instance.chart) instance.window.draw(*instance.chart, instance.open);
        std::erase_if(m_floatingDOMWindows,
            [](const FloatingDOM& instance) { return !instance.open; });

        // Draw settings panel and propagate any style changes to the renderers.
        bool requestSave = false;
        if (m_settings.draw(m_config, requestSave)) {
            m_activeChart->setFootprintSettings(m_config.style.footprintMaxLevels,
                m_config.style.footprintMinLevelTicks, m_config.style.footprintMaxLevelTicks);
            for (auto& [chart, renderer] : m_chartRenderers) { (void)chart; renderer->updateStyle(m_config.style); }
        }
        if (requestSave) {
            saveConfig(m_configPath, m_config);
        }
        }
        ui::drawWatermark(m_showWatermarkAbout,
            static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(m_frameRenderer->logoTexture())));
        if (m_replayControls.isPlaying && m_replayControls.setPlaying && m_replayControls.speed &&
            m_replayControls.setSpeed && m_replayControls.position && m_replayControls.tickCount) {
            ImGui::SetNextWindowPos(ImVec2(ImGui::GetIO().DisplaySize.x - 215.0f, 54.0f), ImGuiCond_FirstUseEver);
            ImGui::SetNextWindowSize(ImVec2(190.0f, 0.0f), ImGuiCond_FirstUseEver);
            ImGui::SetNextWindowBgAlpha(0.94f);
            if (ImGui::Begin("Replay Controls", nullptr, ImGuiWindowFlags_AlwaysAutoResize |
                             ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_NoTitleBar)) {
                const bool playing = m_replayControls.isPlaying();
                const auto count = m_replayControls.tickCount();
                const auto position = std::min(m_replayControls.position(), count);
                ImGui::BeginDisabled(position >= count);
                if (ImGui::Button(position >= count ? "Finished" : (playing ? "Pause" : "Play"), ImVec2(68.0f, 28.0f)))
                    m_replayControls.setPlaying(!playing);
                ImGui::EndDisabled();
                ImGui::SameLine();
                const double speeds[] = {0.25, 0.5, 1.0, 2.0, 5.0, 10.0, 15.0, 20.0};
                const char* labels[] = {"0.25x", "0.5x", "1x", "2x", "5x", "10x", "15x", "20x"};
                int selectedSpeed = 2;
                for (int i = 0; i < 8; ++i)
                    if (std::abs(m_replayControls.speed() - speeds[i]) < 0.001) selectedSpeed = i;
                ImGui::SetNextItemWidth(78.0f);
                if (ImGui::BeginCombo("##replay-speed", labels[selectedSpeed])) {
                    for (int i = 0; i < 8; ++i) {
                        if (ImGui::Selectable(labels[i], selectedSpeed == i)) m_replayControls.setSpeed(speeds[i]);
                    }
                    ImGui::EndCombo();
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Playback speed");
                ImGui::Text("Ticks: %zu / %zu", position, count);
                ImGui::ProgressBar(count == 0 ? 0.0f : static_cast<float>(position) / static_cast<float>(count),
                                   ImVec2(-1.0f, 6.0f), "");
            }
            ImGui::End();
        }
        m_frameRenderer->recordUi();

        if (m_frameRenderer->endFrame()) {
            recreateSwapchain();
        }

        const double frameSeconds = std::chrono::duration<double>(Clock::now() - frameStart).count();
        updateFps(frameSeconds);
    return m_running;
}

void Application::handleEvents()
{
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        if (event.type == SDL_EVENT_QUIT) {
            handleEvent(event);
            continue;
        }
        SDL_Window* eventWindow = SDL_GetWindowFromEvent(&event);
        if (m_replayWindow && m_replayWindow->window()
            && eventWindow == m_replayWindow->window()->handle())
            m_replayWindow->handleEvent(event);
        else
            handleEvent(event);
    }
}

void Application::handleEvent(const SDL_Event& event)
{
    if (m_frameRenderer) m_frameRenderer->activateUiContext();
    ImGui_ImplSDL3_ProcessEvent(&event);
    if (event.type == SDL_EVENT_QUIT) {
        m_running = false;
    } else if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && m_window
               && event.window.windowID == SDL_GetWindowID(m_window->handle())) {
        m_running = false;
    }
}

void Application::recreateSwapchain()
{
    if (!m_window || !m_vulkan || !m_swapchain || !m_frameRenderer) {
        return;
    }

    int width = 0;
    int height = 0;
    m_window->pixelSize(width, height);
    if (width <= 0 || height <= 0) {
        return;
    }

    vkDeviceWaitIdle(m_vulkan->device());
    const VkFormat previousFormat = m_swapchain->format();
    if (m_swapchain->recreate()) {
        m_frameRenderer->onSwapchainRecreated();
        if (m_swapchain->format() != previousFormat && m_rendererInitialized) {
            for (auto& [chart, renderer] : m_chartRenderers) {
                (void)chart;
                renderer->shutdown();
                renderer->initialize(*m_vulkan, m_swapchain->format(), m_config.render,
                                     m_config.style, m_assetRoot / "shaders");
            }
        }
    }
}

void Application::updateFps(double frameSeconds)
{
    if (frameSeconds <= 0.0) {
        return;
    }
    const double instantaneous = 1.0 / frameSeconds;
    m_fps = m_fps <= 0.0 ? instantaneous : m_fps * 0.9 + instantaneous * 0.1;
}

} // namespace vc
