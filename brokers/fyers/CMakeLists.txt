# Fyers v3 + TBT 50-depth broker component for Venom Candle.
cmake_minimum_required(VERSION 3.24)

if(NOT TARGET fyers)
project(fyers_broker LANGUAGES CXX)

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
set(BROKERS_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../include")
set(THIRD_PARTY_DIR "${VENOM_CANDLE_ROOT}/third_party")

# Fyers' official C SDK implements the current HSM authenticated data socket.
# The project is vendored at a pinned upstream tag under third_party.
find_package(PkgConfig REQUIRED)
pkg_check_modules(FYERS_SDK_CJSON REQUIRED IMPORTED_TARGET libcjson)
pkg_check_modules(FYERS_SDK_LWS REQUIRED IMPORTED_TARGET libwebsockets)
set(CJSON_TARGET PkgConfig::FYERS_SDK_CJSON)
set(LWS_FOUND TRUE)
set(LWS_TARGET PkgConfig::FYERS_SDK_LWS)
add_subdirectory("${THIRD_PARTY_DIR}/fyers-c-sdk"
                 "${CMAKE_CURRENT_BINARY_DIR}/fyers-c-sdk")

add_library(fyers STATIC
    FyersAdapter.cpp
    FyersRest.cpp
    FyersProtocol.cpp)

target_compile_features(fyers PUBLIC cxx_std_20)

target_include_directories(fyers
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${THIRD_PARTY_DIR}"
        "${BROKERS_INCLUDE_DIR}"
        "${VENOMCANDLE_SRC_DIR}")

target_link_libraries(fyers
    PUBLIC
        venom_broker_common
        fyers-api-c)

if(TARGET venomcandle_core)
    target_link_libraries(fyers PUBLIC venomcandle_core)
else()
    message(STATUS
        "fyers: venomcandle_core target not found; the host must link the "
        "VenomCandleChartingLib charting library itself.")
endif()

option(FYERS_BUILD_TESTS "Build Fyers protocol/adapter tests" OFF)
if(FYERS_BUILD_TESTS)
    enable_testing()
    add_executable(fyers_protocol_test tests/fyers_protocol_test.cpp)
    target_link_libraries(fyers_protocol_test PRIVATE fyers)
    add_test(NAME fyers_protocol COMMAND fyers_protocol_test)

    add_executable(fyers_adapter_test tests/fyers_adapter_test.cpp)
    target_link_libraries(fyers_adapter_test PRIVATE fyers)
    if(NOT TARGET venomcandle_core)
        target_sources(fyers_adapter_test PRIVATE
            "${VENOMCANDLE_SRC_DIR}/utils/Log.cpp")
    endif()
    add_test(NAME fyers_adapter COMMAND fyers_adapter_test)
endif()

if(MSVC)
    target_compile_options(fyers PRIVATE /W4 /permissive-)
else()
    target_compile_options(fyers PRIVATE -Wall -Wextra -Wpedantic)
endif()

endif() # NOT TARGET fyers
