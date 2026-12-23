cmake_minimum_required(VERSION 3.24)

project(VenomCandle
    VERSION 0.1.0
    DESCRIPTION "GPU accelerated candlestick charting library and demo"
    LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Pine is a small standalone C++ target. Keep its CLI and test programs out of
# the chart build; the application links only the runtime library.
set(PINE_BUILD_TESTS ${BUILD_TESTING})
set(PINE_BUILD_TOOLS OFF)
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../PineScriptEngine"
                 "${CMAKE_CURRENT_BINARY_DIR}/pinescript_engine")

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

# The Engine API is an optional standalone process. Keeping it opt-in means the
# existing chart application has no new dependencies or runtime behaviour.
option(VENOMCANDLE_BUILD_ENGINE_API "Build the standalone VenomCandle Engine API server" OFF)

# ---------------------------------------------------------------------------
# Dependencies
# ---------------------------------------------------------------------------
find_package(SDL3 CONFIG REQUIRED)
find_package(Freetype REQUIRED)
find_package(PNG REQUIRED)
find_package(CURL REQUIRED)

find_package(Vulkan QUIET)
if(NOT Vulkan_FOUND)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(VULKAN REQUIRED IMPORTED_TARGET vulkan)
    add_library(Vulkan::Vulkan ALIAS PkgConfig::VULKAN)
endif()

find_program(GLSLC_EXECUTABLE
    NAMES glslc
    HINTS "$ENV{MINGW_PREFIX}/bin" "C:/msys64/ucrt64/bin")
if(NOT GLSLC_EXECUTABLE)
    message(FATAL_ERROR "glslc was not found. Install shaderc (pacman -S mingw-w64-ucrt-x86_64-shaderc).")
endif()

# ---------------------------------------------------------------------------
# Compiler flags for first-party code only (ImGui is built separately)
# ---------------------------------------------------------------------------
add_library(venomcandle_warnings INTERFACE)
if(MSVC)
    target_compile_options(venomcandle_warnings INTERFACE /W4 /permissive-)
else()
    target_compile_options(venomcandle_warnings INTERFACE -Wall -Wextra -Wpedantic)
endif()

# ---------------------------------------------------------------------------
# Dear ImGui (vendored)
# ---------------------------------------------------------------------------
set(IMGUI_DIR "${CMAKE_CURRENT_SOURCE_DIR}/external/imgui")

add_library(imgui STATIC
    "${IMGUI_DIR}/imgui.cpp"
    "${IMGUI_DIR}/imgui_draw.cpp"
    "${IMGUI_DIR}/imgui_tables.cpp"
    "${IMGUI_DIR}/imgui_widgets.cpp"
    "${IMGUI_DIR}/backends/imgui_impl_sdl3.cpp"
    "${IMGUI_DIR}/backends/imgui_impl_vulkan.cpp"
    "${IMGUI_DIR}/misc/freetype/imgui_freetype.cpp")

target_include_directories(imgui PUBLIC
    "${IMGUI_DIR}"
    "${IMGUI_DIR}/backends"
    "${IMGUI_DIR}/misc/freetype")

target_compile_definitions(imgui PUBLIC IMGUI_ENABLE_FREETYPE)
target_link_libraries(imgui PUBLIC SDL3::SDL3 Vulkan::Vulkan Freetype::Freetype)

# ---------------------------------------------------------------------------
# Core library: data pipeline, chart model, configuration (no GPU/UI deps)
# ---------------------------------------------------------------------------
add_library(venomcandle_core STATIC
    src/core/EarningsAnnouncementMonitor.cpp
    src/utils/Log.cpp
    src/utils/TimeUtils.cpp
    src/utils/Format.cpp
    src/data/Timeframe.cpp
    src/data/CandleSeries.cpp
    src/data/CandleBuilder.cpp
    src/data/Footprint.cpp
    src/data/MarketDataProcessor.cpp
    src/data/TickStorage.cpp
    src/data/AsyncTickWriter.cpp
    src/data/TickPrefetcher.cpp
    src/data/AggregationTimeframe.cpp
    src/data/MultiTimeframeAggregator.cpp
    src/data/PriceLevelAnalytics.cpp
    src/data/MarketDataEngine.cpp
    src/data/MarketDataCache.cpp
    src/data/ReplaySession.cpp
    src/data/BrokerTickFeed.cpp
    src/data/SyntheticFeed.cpp
    src/data/DemoMarketDataSource.cpp
    src/data/DemoOptionChainBroker.cpp
    src/data/TimeAndSalesBuffer.cpp
    src/data/TickClassifier.cpp
    src/data/OptionFlowAnalytics.cpp
    src/charts/ChartViewport.cpp
    src/charts/ChartLayout.cpp
    src/charts/AxisTicks.cpp
    src/charts/Chart.cpp
    src/charts/ChartManager.cpp
    src/layout/LayoutManager.cpp
    src/core/Config.cpp
    src/core/UserPaths.cpp
    src/indicators/api/Indicator.cpp
    src/indicators/api/OverlayIndicator.cpp
    src/indicators/api/PaneIndicator.cpp
    src/indicators/api/IndicatorEngine.cpp
    src/indicators/api/IndicatorPane.cpp)

# Indicator implementations that use ImGui (settings UI). Built into the app
# target so they can link imgui without polluting the headless core library.
set(INDICATOR_BUILTIN_SOURCES
    src/indicators/builtin/overlay/SMA.cpp
    src/indicators/builtin/overlay/EMA.cpp
    src/indicators/builtin/overlay/DeltaProfile.cpp
    src/indicators/builtin/overlay/MarketProfile.cpp
    src/indicators/builtin/overlay/MarketProfileRender.cpp
    src/indicators/builtin/overlay/LimitOrder.cpp
    src/indicators/builtin/overlay/LiquidityHeatmap.cpp
    src/indicators/builtin/overlay/GexHeatmap.cpp
    src/indicators/builtin/overlay/OiWalls.cpp
    src/indicators/builtin/overlay/OiProfile.cpp
    src/indicators/builtin/overlay/BollingerBands.cpp
    src/indicators/builtin/overlay/VWAP.cpp
    src/indicators/builtin/overlay/OURegime.cpp
    src/indicators/builtin/overlay/OrderFlowImbalance.cpp
    src/indicators/builtin/overlay/StackedImbalance.cpp
    src/indicators/builtin/overlay/InstitutionalLevels.cpp
    src/indicators/custom/orderflow/BigTrades.cpp
    src/indicators/ml/LorentzianCore.cpp
    src/indicators/ml/LorentzianClassification.cpp
    src/indicators/ml/Venom930BreakoutCore.cpp
    src/indicators/ml/Venom930Breakout.cpp
    src/indicators/builtin/pane/RSI.cpp
    src/indicators/builtin/pane/MACD.cpp
    src/indicators/builtin/pane/VolumePane.cpp
    src/indicators/builtin/pane/SplitCVD.cpp
    src/indicators/builtin/pane/VolumeDelta.cpp
    src/indicators/builtin/pane/CVD.cpp
    src/indicators/custom/PineScriptPaneIndicator.cpp)

target_include_directories(venomcandle_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(venomcandle_core PUBLIC venomcandle_warnings imgui)

# NSE filing downloader runs on its own worker and keeps the chart frame loop free.
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../CompanyFinanceDownloader"
                 "${CMAKE_CURRENT_BINARY_DIR}/company_finance_downloader")
target_link_libraries(venomcandle_core PUBLIC stockdata_engine)

# ---------------------------------------------------------------------------
# Shaders
# ---------------------------------------------------------------------------
set(SHADER_OUTPUTS)

function(add_shader RELATIVE_PATH)
    get_filename_component(SHADER_DIR "${RELATIVE_PATH}" DIRECTORY)
    set(SHADER_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${RELATIVE_PATH}")
    set(SHADER_OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/shaders/${RELATIVE_PATH}.spv")

    add_custom_command(
        OUTPUT "${SHADER_OUTPUT}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/shaders/${SHADER_DIR}"
        COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.3 -O "${SHADER_SOURCE}" -o "${SHADER_OUTPUT}"
        DEPENDS "${SHADER_SOURCE}"
        COMMENT "Compiling shader ${RELATIVE_PATH}"
        VERBATIM)

    set(SHADER_OUTPUTS ${SHADER_OUTPUTS} "${SHADER_OUTPUT}" PARENT_SCOPE)
endfunction()

add_shader(candles/candles.vert)
add_shader(candles/candles.frag)
add_shader(grid/grid.vert)
add_shader(grid/grid.frag)

add_custom_target(venomcandle_shaders ALL DEPENDS ${SHADER_OUTPUTS})

# ---------------------------------------------------------------------------
# Standalone Engine API server (protocol layer plus directly reusable runtimes)
# ---------------------------------------------------------------------------
if(VENOMCANDLE_BUILD_ENGINE_API)
    find_package(Boost 1.80 CONFIG REQUIRED COMPONENTS json system)

    add_executable(VenomCandleServer
        engine_api/src/main.cpp
        engine_api/src/ApiServer.cpp
        engine_api/src/HostBridgeServer.cpp)
    target_include_directories(VenomCandleServer PRIVATE engine_api/include)
    target_link_libraries(VenomCandleServer PRIVATE
        pine
        Boost::json
        Boost::system
        venomcandle_warnings)
    if(WIN32)
        target_link_libraries(VenomCandleServer PRIVATE ws2_32 mswsock)
    endif()
endif()

# ---------------------------------------------------------------------------
# Application
# ---------------------------------------------------------------------------
add_executable(VenomCandle
    src/main.cpp
    src/core/Application.cpp
    src/charts/ChartIndicatorTemplates.cpp
    src/core/ReplayWindow.cpp
    src/platform/Window.cpp
    src/graphics/VulkanContext.cpp
    src/graphics/Swapchain.cpp
    src/graphics/GpuBuffer.cpp
    src/graphics/Pipeline.cpp
    src/graphics/FrameRenderer.cpp
    src/renderers/ChartRenderer.cpp
    src/renderers/GridRenderer.cpp
    src/renderers/candles/CandlestickRenderer.cpp
    src/renderers/footprint/FootprintRenderer.cpp
    src/renderers/tpo/TpoRenderer.cpp
    src/renderers/IndicatorOverlayRenderer.cpp
    src/renderers/OptionsGraphRenderer.cpp
    src/ui/tools/OptionsChainWindow.cpp
    src/ui/tools/StraddleStrangleChartWindow.cpp
    src/ui/tools/VannaCharmExposureWindow.cpp
    src/ui/tools/OptionHeatmapWindow.cpp
    src/ui/tools/OptionsFlowWindow.cpp
    src/ui/tools/DOMWindow.cpp
    src/ui/InputState.cpp
    src/ui/ChartInteraction.cpp
    src/ui/ChartOverlay.cpp
    src/ui/IndicatorLegend.cpp
    src/ui/ChartToolIcons.cpp
    src/ui/ChartToolBar.cpp
    src/tools/ToolManager.cpp
    src/tools/DrawingPrimitives.cpp
    src/tools/builtin/BuiltinTools.cpp
    src/tools/builtin/CursorTool.cpp
    src/tools/builtin/TrendLineTool.cpp
    src/tools/builtin/HorizontalLineTool.cpp
    src/tools/builtin/FibonacciTool.cpp
    src/tools/builtin/LineVariantTools.cpp
    src/tools/builtin/PolylineTool.cpp
    src/tools/builtin/BrushTool.cpp
    src/tools/builtin/LongShortPositionTool.cpp
    src/tools/builtin/DatePriceRangeTool.cpp
    src/tools/builtin/MagnifierTool.cpp
    src/tools/builtin/AnchoredVwapTool.cpp
    src/tools/builtin/VolumeProfileTool.cpp
    src/tools/builtin/FixedRangeTimeProfileTool.cpp
    src/tools/builtin/TwoPointGesture.h
    src/tools/builtin/TextTool.cpp
    src/tools/builtin/FlagTool.cpp
    src/tools/builtin/RulerTool.cpp
    src/tools/builtin/EraserTool.cpp
    src/tools/builtin/ToggleTools.cpp
    src/ui/TimeframeToolbar.cpp
    src/ui/ChartHeaderBar.cpp
    src/ui/TradingBuddy.cpp
    src/ui/tools/ToolsMenu.cpp
    src/ui/tools/TimeAndSalesWindow.cpp
    src/ui/LayoutPresetPicker.cpp
    src/ui/SettingsPanel.cpp
    ${INDICATOR_BUILTIN_SOURCES})

target_link_libraries(VenomCandle PRIVATE
    venomcandle_core
    pine
    imgui
    SDL3::SDL3
    Vulkan::Vulkan)
target_link_libraries(VenomCandle PRIVATE CURL::libcurl)
if(VENOMCANDLE_BUILD_ENGINE_API)
    target_sources(VenomCandle PRIVATE src/core/DesktopHostBridge.cpp)
    target_link_libraries(VenomCandle PRIVATE Boost::json)
    target_compile_definitions(VenomCandle PRIVATE VC_ENABLE_ENGINE_HOST_BRIDGE=1)
endif()
target_link_libraries(VenomCandle PRIVATE PNG::PNG)

add_dependencies(VenomCandle venomcandle_shaders)

add_custom_command(TARGET VenomCandle POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:VenomCandle>/shaders"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${CMAKE_CURRENT_BINARY_DIR}/shaders"
        "$<TARGET_FILE_DIR:VenomCandle>/shaders"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:VenomCandle>/config"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/config"
        "$<TARGET_FILE_DIR:VenomCandle>/config"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:VenomCandle>/fonts"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${IMGUI_DIR}/misc/fonts/Karla-Regular.ttf"
        "$<TARGET_FILE_DIR:VenomCandle>/fonts/Karla-Regular.ttf"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:VenomCandle>/assets/appImages"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/appImages/venom-candle-64.png"
        "$<TARGET_FILE_DIR:VenomCandle>/assets/appImages/venom-candle-64.png"
    VERBATIM)

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
enable_testing()

add_executable(venomcandle_tests
    tests/test_candles.cpp)

target_link_libraries(venomcandle_tests PRIVATE venomcandle_core)
target_include_directories(venomcandle_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")

add_test(NAME candle_pipeline COMMAND venomcandle_tests)

add_executable(venomcandle_market_data_tests tests/test_market_data.cpp)
target_link_libraries(venomcandle_market_data_tests PRIVATE venomcandle_core)
target_include_directories(venomcandle_market_data_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
add_test(NAME market_data_engine COMMAND venomcandle_market_data_tests)

add_executable(venomcandle_replay_tests tests/test_replay.cpp)
target_link_libraries(venomcandle_replay_tests PRIVATE venomcandle_core)
target_include_directories(venomcandle_replay_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
add_test(NAME replay_session COMMAND venomcandle_replay_tests)

add_executable(venomcandle_market_data_bench benchmarks/bench_market_data.cpp)
target_link_libraries(venomcandle_market_data_bench PRIVATE venomcandle_core)
target_include_directories(venomcandle_market_data_bench PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
if(WIN32)
    target_link_libraries(venomcandle_market_data_bench PRIVATE Psapi)
endif()
