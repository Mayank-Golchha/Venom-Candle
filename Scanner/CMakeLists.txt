cmake_minimum_required(VERSION 3.20)

project(VenomScanner VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(VENOM_SCANNER_BUILD_TESTS "Build scanner unit tests" ON)
option(VENOM_SCANNER_BUILD_BENCHMARKS "Build scanner benchmarks" ON)
option(VENOM_SCANNER_NATIVE "Enable host-specific CPU tuning" OFF)

set(VENOM_SCANNER_SOURCES
    src/config.cpp
    src/market_data.cpp
    src/fundamentals.cpp
    src/universe.cpp
    src/indicator_engine.cpp
    src/indicators.cpp
    src/expression.cpp
    src/engine.cpp
    src/scanner.cpp
    src/ranking.cpp
    src/options.cpp
    src/realtime.cpp
    src/custom_scanners/gex_absorption_scanner.cpp
    src/custom_scanners/returns_scanner.cpp
    src/events.cpp
    src/history.cpp
    src/incremental.cpp
    src/serialize.cpp
    src/internal/json.cpp
    src/internal/thread_pool.cpp
)

add_library(venom_scanner STATIC ${VENOM_SCANNER_SOURCES})

target_include_directories(venom_scanner
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_compile_features(venom_scanner PUBLIC cxx_std_20)

find_package(Threads REQUIRED)
target_link_libraries(venom_scanner PUBLIC Threads::Threads)

if(MSVC)
    target_compile_options(venom_scanner PRIVATE /W4 /permissive-)
else()
    target_compile_options(venom_scanner PRIVATE -Wall -Wextra -Wpedantic)
    if(VENOM_SCANNER_NATIVE)
        target_compile_options(venom_scanner PRIVATE -O3 -march=native)
    endif()
endif()

# Make the reference configuration available next to build outputs.
add_custom_command(TARGET venom_scanner POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory
        "$<TARGET_FILE_DIR:venom_scanner>/config"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/config/scanner.json"
        "$<TARGET_FILE_DIR:venom_scanner>/config/scanner.json"
    VERBATIM)

if(VENOM_SCANNER_BUILD_TESTS)
    enable_testing()
    add_executable(venom_scanner_tests
        tests/test_main.cpp
        tests/test_extended.cpp
    )
    target_link_libraries(venom_scanner_tests PRIVATE venom_scanner)
    target_compile_definitions(venom_scanner_tests PRIVATE
        VENOM_SCANNER_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME venom_scanner_tests COMMAND venom_scanner_tests)
    set_tests_properties(venom_scanner_tests PROPERTIES
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
endif()

if(VENOM_SCANNER_BUILD_BENCHMARKS)
    add_executable(venom_scanner_benchmark benchmarks/benchmark.cpp)
    target_link_libraries(venom_scanner_benchmark PRIVATE venom_scanner)
    target_compile_definitions(venom_scanner_benchmark PRIVATE
        VENOM_SCANNER_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
endif()
