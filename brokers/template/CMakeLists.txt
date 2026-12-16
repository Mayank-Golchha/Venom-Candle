# Starter broker CMake project.
#
# To create a new broker:
#   1. Copy this directory to brokers/<broker-id>/.
#   2. Rename ExampleAdapter.* and change the target name below to <broker-id>.
#   3. Add the adapter to brokers/BrokerRegistration.cpp with one factory line.
#   4. Update broker.json, credentials.schema.json and logo.svg.
#
# The aggregate brokers/CMakeLists.txt detects brokers/<broker-id>/CMakeLists.txt
# automatically; this template folder is excluded from that automatic build
# until it is copied and renamed.
cmake_minimum_required(VERSION 3.24)

if(NOT TARGET example)
    project(example_broker LANGUAGES CXX)

    set(CMAKE_CXX_STANDARD 20)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)

    if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
        set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
    endif()

    if(NOT TARGET venom_broker_common)
        add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../common"
                         "${CMAKE_CURRENT_BINARY_DIR}/common")
    endif()

    if(NOT DEFINED VENOM_CANDLE_ROOT)
        set(VENOM_CANDLE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../..")
    endif()
    set(VENOMCANDLE_SRC_DIR "${VENOM_CANDLE_ROOT}/VenomCandleChartingLib/src")
    set(BROKERS_INCLUDE_DIR "${VENOM_CANDLE_ROOT}/brokers/include")
    set(THIRD_PARTY_DIR "${VENOM_CANDLE_ROOT}/third_party")

    add_library(example STATIC
        ExampleAdapter.cpp)

    target_compile_features(example PUBLIC cxx_std_20)
    target_include_directories(example
        PUBLIC
            "${CMAKE_CURRENT_SOURCE_DIR}"
            "${THIRD_PARTY_DIR}"
            "${BROKERS_INCLUDE_DIR}"
            "${VENOMCANDLE_SRC_DIR}")

    target_link_libraries(example PUBLIC venom_broker_common)

    if(TARGET venomcandle_core)
        target_link_libraries(example PUBLIC venomcandle_core)
    endif()

    if(MSVC)
        target_compile_options(example PRIVATE /W4 /permissive-)
    else()
        target_compile_options(example PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endif()
