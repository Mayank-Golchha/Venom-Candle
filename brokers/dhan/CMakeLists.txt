# DhanHQ v2 broker component for Venom Candle.
#
# The adapter self-registers with BrokerRegistry (VC_REGISTER_BROKER), so its
# object files must reach the final executable instead of sitting unreferenced
# in a static archive. `dhan_objects` builds them once and the `dhan` interface
# target exposes those objects to every consumer, including the aggregate
# `venom_brokers` target.
#
# Standalone build:
#   cmake -S brokers/dhan -B build/dhan -G Ninja
#   cmake --build build/dhan
#
# Dependencies (see README.md):
#   - C++20 compiler
#   - libcurl (REST)
#   - Boost.Beast + Boost.Asio (WebSocket transport)
#   - OpenSSL (TLS)
#   - Threads
#   - nlohmann::json (vendored under <project>/third_party/)
cmake_minimum_required(VERSION 3.24)

if(NOT TARGET dhan)
project(dhan_broker LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# Shared broker infrastructure -------------------------------------------------
if(NOT TARGET venom_broker_common)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../common"
                     "${CMAKE_CURRENT_BINARY_DIR}/common")
endif()

# Locate the charting library + broker contract -----------------------------
if(NOT DEFINED VENOM_CANDLE_ROOT)
    set(VENOM_CANDLE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../..")
endif()
set(VENOMCANDLE_SRC_DIR "${VENOM_CANDLE_ROOT}/VenomCandleChartingLib/src")
set(BROKERS_INCLUDE_DIR "${VENOM_CANDLE_ROOT}/brokers/include")
set(THIRD_PARTY_DIR "${VENOM_CANDLE_ROOT}/third_party")

# Component -----------------------------------------------------------------
add_library(dhan_objects OBJECT
    DhanAdapter.cpp
    DhanRest.cpp
    DhanProtocol.cpp)

target_compile_features(dhan_objects PUBLIC cxx_std_20)

target_include_directories(dhan_objects
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${THIRD_PARTY_DIR}"
        "${BROKERS_INCLUDE_DIR}"
        "${VENOMCANDLE_SRC_DIR}")

target_link_libraries(dhan_objects PUBLIC venom_broker_common)

if(TARGET venomcandle_core)
    target_link_libraries(dhan_objects PUBLIC venomcandle_core)
else()
    message(STATUS
        "dhan: venomcandle_core target not found; the host must link the "
        "VenomCandleChartingLib charting library itself.")
endif()

# Interface target consumed by the aggregate build and by tests. Exposing the
# object files as interface sources makes the self-registration constructor
# part of the final executable rather than a discarded archive member.
add_library(dhan INTERFACE)
target_sources(dhan INTERFACE $<TARGET_OBJECTS:dhan_objects>)
target_compile_features(dhan INTERFACE cxx_std_20)
target_include_directories(dhan
    INTERFACE
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${THIRD_PARTY_DIR}"
        "${BROKERS_INCLUDE_DIR}"
        "${VENOMCANDLE_SRC_DIR}")
target_link_libraries(dhan INTERFACE venom_broker_common)
if(TARGET venomcandle_core)
    target_link_libraries(dhan INTERFACE venomcandle_core)
endif()

# Tests ---------------------------------------------------------------------
option(DHAN_BUILD_TESTS "Build Dhan protocol tests" OFF)
if(DHAN_BUILD_TESTS)
    enable_testing()
    add_executable(dhan_protocol_test tests/dhan_protocol_test.cpp)
    target_link_libraries(dhan_protocol_test PRIVATE dhan)
    if(NOT TARGET venomcandle_core)
        target_sources(dhan_protocol_test PRIVATE
            "${VENOMCANDLE_SRC_DIR}/utils/Log.cpp")
    endif()
    add_test(NAME dhan_protocol COMMAND dhan_protocol_test)
endif()

# Warnings (match workspace style; not fatal)
if(MSVC)
    target_compile_options(dhan_objects PRIVATE /W4 /permissive-)
else()
    target_compile_options(dhan_objects PRIVATE -Wall -Wextra -Wpedantic)
endif()

endif() # NOT TARGET dhan
