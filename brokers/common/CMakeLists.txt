# Shared broker infrastructure: WebSocket/REST transport, pacing, subscriptions,
# depth normalization, history helpers and authentication utilities.
#
# Broker adapters link this target and keep only their own endpoints, message
# formats and protocol decoders.
cmake_minimum_required(VERSION 3.24)

if(NOT TARGET venom_broker_common)
    if(NOT DEFINED VENOM_CANDLE_ROOT)
        set(VENOM_CANDLE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../..")
    endif()
    set(VENOMCANDLE_SRC_DIR "${VENOM_CANDLE_ROOT}/VenomCandleChartingLib/src")
    set(BROKERS_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../include")
    set(THIRD_PARTY_DIR "${VENOM_CANDLE_ROOT}/third_party")

    find_package(CURL REQUIRED)
    find_package(OpenSSL REQUIRED)
    find_package(Boost REQUIRED)
    find_package(Threads REQUIRED)

    add_library(venom_broker_common STATIC
        src/WebSocketClient.cpp
        src/RestClient.cpp
        src/Totp.cpp
        src/HistoryUtils.cpp)

    target_compile_features(venom_broker_common PUBLIC cxx_std_20)
    target_include_directories(venom_broker_common
        PUBLIC
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
            "${BROKERS_INCLUDE_DIR}"
            "${VENOMCANDLE_SRC_DIR}"
            "${THIRD_PARTY_DIR}")
    target_link_libraries(venom_broker_common
        PUBLIC
            CURL::libcurl
            OpenSSL::SSL
            OpenSSL::Crypto
            Boost::headers
            Threads::Threads)

    if(TARGET venomcandle_core)
        target_link_libraries(venom_broker_common PUBLIC venomcandle_core)
    endif()

    if(WIN32)
        target_link_libraries(venom_broker_common PUBLIC ws2_32 mswsock bcrypt)
    endif()
    if(UNIX AND NOT APPLE)
        target_link_libraries(venom_broker_common PUBLIC dl)
    endif()

    if(MSVC)
        target_compile_options(venom_broker_common PRIVATE /W4 /permissive-)
    else()
        target_compile_options(venom_broker_common PRIVATE -Wall -Wextra -Wpedantic)
    endif()

    option(BROKER_COMMON_BUILD_TESTS "Build shared broker infrastructure tests" OFF)
    if(BROKER_COMMON_BUILD_TESTS)
        enable_testing()
        add_executable(broker_common_test tests/broker_common_test.cpp)
        target_link_libraries(broker_common_test PRIVATE venom_broker_common)
        add_test(NAME broker_common COMMAND broker_common_test)
    endif()
endif()
