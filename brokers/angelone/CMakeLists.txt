# Angel One SmartAPI broker component for Venom Candle.
#
# Self-contained, portable C++20 library. NOT added to VenomCandleChartingLib;
# the host links `angelone` and `venomcandle_core` (charting library).
#
# Standalone build:
#   cmake -S brokers/angelone -B build/angelone
#   cmake --build build/angelone
# Or `add_subdirectory(brokers/angelone)` from a host that already built
# `venomcandle_core`.
#
# Dependencies (see README.md):
#   - C++20 compiler
#   - libcurl (REST; find_package(CURL))
#   - Boost.Beast + Boost.Asio (header-only; find_package(Boost))
#   - OpenSSL (TLS for wss; find_package(OpenSSL))
#   - Threads
#   - nlohmann::json (vendored under <project>/third_party/)
cmake_minimum_required(VERSION 3.24)

if(NOT TARGET angelone) # allow add_subdirectory with pre-set project
project(angelone_broker LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# Shared broker infrastructure -------------------------------------------------
# Adds the generic WebSocket/REST/pacing/depth/history components when this
# broker is built standalone. The aggregate brokers/CMakeLists.txt adds it once.
if(NOT TARGET venom_broker_common)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../common"
                     "${CMAKE_CURRENT_BINARY_DIR}/common")
endif()

# Locate the charting library + broker contract -----------------------------
# Allow callers to point at the workspace root; default to two levels up.
if(NOT DEFINED VENOM_CANDLE_ROOT)
    set(VENOM_CANDLE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../..")
endif()
set(VENOMCANDLE_SRC_DIR "${VENOM_CANDLE_ROOT}/VenomCandleChartingLib/src")
set(BROKERS_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../include")
# Vendored third-party headers live at the project root, shared by all brokers.
set(THIRD_PARTY_DIR "${VENOM_CANDLE_ROOT}/third_party")

# Component -----------------------------------------------------------------
add_library(angelone STATIC
    AngelOneAdapter.cpp
    AngelOneRest.cpp
    AngelOneProtocol.cpp
    AngelOneWebSocket.cpp)

target_compile_features(angelone PUBLIC cxx_std_20)

target_include_directories(angelone
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}"           # AngelOne*.h
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${THIRD_PARTY_DIR}"                    # vendored nlohmann/json
        "${BROKERS_INCLUDE_DIR}"                # brokers/BrokerAdapter.h
        "${VENOMCANDLE_SRC_DIR}")               # vc data headers

target_link_libraries(angelone
    PUBLIC
        venom_broker_common)

# Link the charting library when available ----------------------------------
if(TARGET venomcandle_core)
    target_link_libraries(angelone PUBLIC venomcandle_core)
else()
    message(STATUS
        "angelone: venomcandle_core target not found; the host must link the "
        "VenomCandleChartingLib charting library itself.")
endif()

# Tests ---------------------------------------------------------------------
option(ANGELONE_BUILD_TESTS "Build Angel One protocol/adapter tests" OFF)
if(ANGELONE_BUILD_TESTS)
    enable_testing()
    add_executable(angelone_protocol_test tests/angelone_protocol_test.cpp)
    target_link_libraries(angelone_protocol_test PRIVATE angelone)
    add_test(NAME angelone_protocol COMMAND angelone_protocol_test)

    add_executable(angelone_adapter_test tests/angelone_adapter_test.cpp)
    target_link_libraries(angelone_adapter_test PRIVATE angelone)
    # Standalone broker builds do not define venomcandle_core; the adapter only
    # needs the small logging translation unit from the charting library.
    if(NOT TARGET venomcandle_core)
        target_sources(angelone_adapter_test PRIVATE
            "${VENOMCANDLE_SRC_DIR}/utils/Log.cpp")
    endif()
    add_test(NAME angelone_adapter COMMAND angelone_adapter_test)
endif()

# Warnings (match workspace style; not fatal)
if(MSVC)
    target_compile_options(angelone PRIVATE /W4 /permissive-)
else()
    target_compile_options(angelone PRIVATE -Wall -Wextra -Wpedantic)
endif()

endif() # NOT TARGET angelone
