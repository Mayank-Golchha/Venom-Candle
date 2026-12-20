# Venom Candle Terminal
#
# A desktop terminal that combines the VenomCandle chart engine, broker
# adapters, and the scanner library in one application.
#
# Build:
#   cmake -S terminal -B build/terminal -G Ninja \
#         -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=C:/msys64/ucrt64
#   cmake --build build/terminal
#
# Run:
#   build/terminal/bin/VenomTerminal
cmake_minimum_required(VERSION 3.24)

project(VenomTerminal VERSION 0.1.0 LANGUAGES CXX)
include(CTest)

option(VENOMTERMINAL_ENABLE_ENGINE_HOST_BRIDGE
    "Allow the broker terminal's charts to register with VenomCandleServer" OFF)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

# ---------------------------------------------------------------------------
# Workspace layout
# ---------------------------------------------------------------------------
get_filename_component(VENOM_CANDLE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
set(VENOMCANDLE_SOURCE_DIR "${VENOM_CANDLE_ROOT}/VenomCandleChartingLib")
set(VENOMCANDLE_BINARY_DIR "${CMAKE_BINARY_DIR}/chartlib")
set(BROKER_SOURCE_DIR "${VENOM_CANDLE_ROOT}/brokers")
set(ANGELONE_SOURCE_DIR "${BROKER_SOURCE_DIR}/angelone")
set(FYERS_SOURCE_DIR "${BROKER_SOURCE_DIR}/fyers")
set(DHAN_SOURCE_DIR "${BROKER_SOURCE_DIR}/dhan")
set(ZERODHA_SOURCE_DIR "${BROKER_SOURCE_DIR}/zerodha")
set(GROWW_SOURCE_DIR "${BROKER_SOURCE_DIR}/groww")
set(VENOM_SCANNER_SOURCE_DIR "${VENOM_CANDLE_ROOT}/Scanner")

if(NOT EXISTS "${VENOMCANDLE_SOURCE_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "VenomCandleChartingLib was not found at ${VENOMCANDLE_SOURCE_DIR}")
endif()
if(NOT EXISTS "${ANGELONE_SOURCE_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "Angel One adapter was not found at ${ANGELONE_SOURCE_DIR}")
endif()
if(NOT EXISTS "${FYERS_SOURCE_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "Fyers adapter was not found at ${FYERS_SOURCE_DIR}")
endif()
if(NOT EXISTS "${DHAN_SOURCE_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "Dhan adapter was not found at ${DHAN_SOURCE_DIR}")
endif()
if(NOT EXISTS "${ZERODHA_SOURCE_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "Zerodha adapter was not found at ${ZERODHA_SOURCE_DIR}")
endif()
if(NOT EXISTS "${GROWW_SOURCE_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "Groww adapter was not found at ${GROWW_SOURCE_DIR}")
endif()

# Chart engine (defines venomcandle_core, imgui, venomcandle_shaders, ...).
add_subdirectory("${VENOMCANDLE_SOURCE_DIR}" "${VENOMCANDLE_BINARY_DIR}")
# The terminal's host IPC bridge is opt-in; the regular broker app remains
# independent from the API server unless explicitly configured as a host.
if(VENOMTERMINAL_ENABLE_ENGINE_HOST_BRIDGE)
    find_package(Boost 1.80 CONFIG REQUIRED COMPONENTS json system)
endif()
# Imported dependency targets created inside the chart subdirectory are scoped
# there, so find PNG again for the host-side broker catalog's decoder.
find_package(PNG REQUIRED)

# Broker adapters. Added after the chart engine so `angelone` can link
# venomcandle_core (the vc data headers) when that target exists.
add_subdirectory("${ANGELONE_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/angelone")
add_subdirectory("${FYERS_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/fyers")
add_subdirectory("${DHAN_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/dhan")
add_subdirectory("${ZERODHA_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/zerodha")
add_subdirectory("${GROWW_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/groww")

# Scanner is a library inside Venom Terminal. Its standalone CMake project is
# intentionally not configured or built as a separate application.
file(GLOB_RECURSE VENOM_SCANNER_SOURCES CONFIGURE_DEPENDS
    "${VENOM_SCANNER_SOURCE_DIR}/src/*.cpp")
add_library(venom_scanner STATIC ${VENOM_SCANNER_SOURCES})
target_include_directories(venom_scanner PUBLIC "${VENOM_SCANNER_SOURCE_DIR}/include"
    PRIVATE "${VENOM_SCANNER_SOURCE_DIR}/src")
target_compile_features(venom_scanner PUBLIC cxx_std_20)
find_package(Threads REQUIRED)
target_link_libraries(venom_scanner PUBLIC Threads::Threads)

# ---------------------------------------------------------------------------
# Reuse the chart demo's application shell
#
# The chart project builds its window/Vulkan/ImGui shell directly into the
# `VenomCandle` executable, not into a library. Reuse its chart source list
# while excluding the API demo entry point and, by default, the optional host
# bridge so normal terminal startup retains its pre-API behavior.
# ---------------------------------------------------------------------------
get_target_property(_venomcandle_app_sources VenomCandle SOURCES)
if(NOT _venomcandle_app_sources)
    message(FATAL_ERROR "Could not read the VenomCandle application sources")
endif()

set(_terminal_chart_sources "")
foreach(_src IN LISTS _venomcandle_app_sources)
    if(NOT IS_ABSOLUTE "${_src}")
        set(_src "${VENOMCANDLE_SOURCE_DIR}/${_src}")
    endif()
    get_filename_component(_name "${_src}" NAME)
    if(_name STREQUAL "main.cpp" OR
       (_name STREQUAL "DesktopHostBridge.cpp" AND NOT VENOMTERMINAL_ENABLE_ENGINE_HOST_BRIDGE))
        continue()
    endif()
    list(APPEND _terminal_chart_sources "${_src}")
endforeach()

add_library(venomterminal_chart STATIC ${_terminal_chart_sources})
target_link_libraries(venomterminal_chart PUBLIC
    venomcandle_core
    pine
    imgui
    PNG::PNG)
if(VENOMTERMINAL_ENABLE_ENGINE_HOST_BRIDGE)
    # Application's public header conditionally adds members when this bridge
    # is enabled. Consumers (including VenomTerminal's main.cpp) must compile
    # with the same definition or Application's class layout will disagree.
    target_compile_definitions(venomterminal_chart PUBLIC VC_ENABLE_ENGINE_HOST_BRIDGE=1)
    target_link_libraries(venomterminal_chart PUBLIC Boost::json)
endif()

# ---------------------------------------------------------------------------
# Terminal executable
#
# The login screen uses SDL3's renderer backend (lightweight, no Vulkan
# boilerplate). After a broker connects, the chart opens in the regular
# Vulkan-backed Application window.
# ---------------------------------------------------------------------------
add_executable(VenomTerminal
    ../dashboard/VenomDashboard.cpp
    src/main.cpp
    src/Theme.cpp
    src/BrokerCatalog.cpp
    src/BrokerFactory.cpp
    src/ReplayCsvAdapter.cpp
    src/OptionSymbols.cpp
    src/OptionChainConnector.cpp
    src/LoginScreen.cpp
    "${VENOMCANDLE_SOURCE_DIR}/external/imgui/backends/imgui_impl_sdlrenderer3.cpp")

target_link_libraries(VenomTerminal PRIVATE
    venomterminal_chart
    venom_scanner
    angelone
    fyers
    dhan
    zerodha
    groww)

if(MSVC)
    target_compile_options(VenomTerminal PRIVATE /W4 /permissive-)
else()
    target_compile_options(VenomTerminal PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_dependencies(VenomTerminal venomcandle_shaders)
if(VENOMCANDLE_BUILD_ENGINE_API)
    # Keep the standalone demo host available beside the API server.
    add_dependencies(VenomTerminal VenomCandle)
endif()

# Runtime assets the chart engine expects next to the executable.
set(VENOM_BROKER_COPY_COMMANDS)
file(GLOB _broker_directories LIST_DIRECTORIES true "${BROKER_SOURCE_DIR}/*")
foreach(_broker_dir IN LISTS _broker_directories)
    get_filename_component(_broker_name "${_broker_dir}" NAME)
    if(_broker_name STREQUAL "common" OR _broker_name STREQUAL "include" OR _broker_name STREQUAL "template")
        continue()
    endif()
    list(APPEND VENOM_BROKER_COPY_COMMANDS
        COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:VenomTerminal>/brokers/${_broker_name}")
    foreach(_metadata broker.json credentials.schema.json)
        if(EXISTS "${_broker_dir}/${_metadata}")
            list(APPEND VENOM_BROKER_COPY_COMMANDS
                COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                    "${_broker_dir}/${_metadata}"
                    "$<TARGET_FILE_DIR:VenomTerminal>/brokers/${_broker_name}/${_metadata}")
        endif()
    endforeach()
    file(GLOB _broker_logos "${_broker_dir}/*.png")
    foreach(_logo IN LISTS _broker_logos)
        get_filename_component(_logo_name "${_logo}" NAME)
        list(APPEND VENOM_BROKER_COPY_COMMANDS
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${_logo}"
                "$<TARGET_FILE_DIR:VenomTerminal>/brokers/${_broker_name}/${_logo_name}")
    endforeach()
endforeach()
add_custom_command(TARGET VenomTerminal POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E make_directory
        "$<TARGET_FILE_DIR:VenomTerminal>/shaders"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${VENOMCANDLE_BINARY_DIR}/shaders"
        "$<TARGET_FILE_DIR:VenomTerminal>/shaders"
    COMMAND "${CMAKE_COMMAND}" -E make_directory
        "$<TARGET_FILE_DIR:VenomTerminal>/config"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${VENOMCANDLE_SOURCE_DIR}/config"
        "$<TARGET_FILE_DIR:VenomTerminal>/config"
    COMMAND "${CMAKE_COMMAND}" -E make_directory
        "$<TARGET_FILE_DIR:VenomTerminal>/fonts"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${VENOMCANDLE_SOURCE_DIR}/external/imgui/misc/fonts/Karla-Regular.ttf"
        "$<TARGET_FILE_DIR:VenomTerminal>/fonts/Karla-Regular.ttf"
    COMMAND "${CMAKE_COMMAND}" -E make_directory
        "$<TARGET_FILE_DIR:VenomTerminal>/assets/appImages"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${VENOMCANDLE_SOURCE_DIR}/assets/appImages/venom-candle-64.png"
        "$<TARGET_FILE_DIR:VenomTerminal>/assets/appImages/venom-candle-64.png"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${VENOMCANDLE_SOURCE_DIR}/assets/appImages/venom-candle.ico"
        "$<TARGET_FILE_DIR:VenomTerminal>/assets/appImages/venom-candle.ico"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:VenomTerminal>/brokers"
    ${VENOM_BROKER_COPY_COMMANDS}
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/config/options_symbols.json"
        "$<TARGET_FILE_DIR:VenomTerminal>/config/options_symbols.json"
    VERBATIM)
