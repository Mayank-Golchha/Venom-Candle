# Groww Trading API broker component for Venom Candle.
#
# The adapter self-registers with BrokerRegistry (VC_REGISTER_BROKER), so its
# object files must reach the final executable instead of sitting unreferenced
# in a static archive. `groww_objects` builds them once and the `groww`
# interface target exposes those objects to every consumer, including the
# aggregate `venom_brokers` target.
#
# Standalone build:
#   cmake -S brokers/groww -B build/groww -G Ninja
#   cmake --build build/groww
#
# Dependencies (see README.md):
#   - C++20 compiler
#   - libcurl (REST)
#   - OpenSSL (TLS and the login checksum)
#   - Threads
#   - nlohmann::json (vendored under <project>/third_party/)
cmake_minimum_required(VERSION 3.24)

if(NOT TARGET groww)
project(groww_broker LANGUAGES CXX)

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
add_library(groww_objects OBJECT
    GrowwAdapter.cpp
    GrowwRest.cpp
    GrowwProtocol.cpp)

target_compile_features(groww_objects PUBLIC cxx_std_20)

target_include_directories(groww_objects
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${THIRD_PARTY_DIR}"
        "${BROKERS_INCLUDE_DIR}"
        "${VENOMCANDLE_SRC_DIR}")

target_link_libraries(groww_objects PUBLIC venom_broker_common)

if(TARGET venomcandle_core)
    target_link_libraries(groww_objects PUBLIC venomcandle_core)
else()
    message(STATUS
        "groww: venomcandle_core target not found; the host must link the "
        "VenomCandleChartingLib charting library itself.")
endif()

# Interface target consumed by the aggregate build and by tests. Exposing the
# object files as interface sources makes the self-registration constructor
# part of the final executable rather than a discarded archive member.
add_library(groww INTERFACE)
target_sources(groww INTERFACE $<TARGET_OBJECTS:groww_objects>)
target_compile_features(groww INTERFACE cxx_std_20)
target_include_directories(groww
    INTERFACE
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${THIRD_PARTY_DIR}"
        "${BROKERS_INCLUDE_DIR}"
        "${VENOMCANDLE_SRC_DIR}")
target_link_libraries(groww INTERFACE venom_broker_common)
if(TARGET venomcandle_core)
    target_link_libraries(groww INTERFACE venomcandle_core)
endif()

# Tests ---------------------------------------------------------------------
option(GROWW_BUILD_TESTS "Build Groww protocol tests" OFF)
if(GROWW_BUILD_TESTS)
    enable_testing()
    add_executable(groww_protocol_test tests/groww_protocol_test.cpp)
    target_link_libraries(groww_protocol_test PRIVATE groww)
    if(NOT TARGET venomcandle_core)
        target_sources(groww_protocol_test PRIVATE
            "${VENOMCANDLE_SRC_DIR}/utils/Log.cpp")
    endif()
    add_test(NAME groww_protocol COMMAND groww_protocol_test)
endif()

# Warnings (match workspace style; not fatal)
if(MSVC)
    target_compile_options(groww_objects PRIVATE /W4 /permissive-)
else()
    target_compile_options(groww_objects PRIVATE -Wall -Wextra -Wpedantic)
endif()

endif() # NOT TARGET groww
