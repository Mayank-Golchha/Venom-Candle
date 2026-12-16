# Broker aggregate build.
#
# Adds the shared infrastructure plus every broker folder that has a
# CMakeLists.txt. A new broker is picked up automatically; its target name must
# match its folder name (the template documents this). The host only needs:
#
#   add_subdirectory(brokers)
#   target_link_libraries(your_app PRIVATE venom_brokers)
cmake_minimum_required(VERSION 3.24)

if(NOT DEFINED VENOM_CANDLE_ROOT)
    get_filename_component(VENOM_CANDLE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
endif()

if(NOT TARGET venom_broker_common)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/common"
                     "${CMAKE_CURRENT_BINARY_DIR}/common")
endif()

set(_venom_broker_targets "")
file(GLOB _venom_broker_entries LIST_DIRECTORIES true CONFIGURE_DEPENDS
     "${CMAKE_CURRENT_SOURCE_DIR}/*")
foreach(_entry IN LISTS _venom_broker_entries)
    if(IS_DIRECTORY "${_entry}")
        get_filename_component(_name "${_entry}" NAME)
        if(NOT _name STREQUAL "common"
           AND NOT _name STREQUAL "include"
           AND NOT _name STREQUAL "template"
           AND EXISTS "${_entry}/CMakeLists.txt")
            add_subdirectory("${_entry}" "${CMAKE_CURRENT_BINARY_DIR}/${_name}")
            list(APPEND _venom_broker_targets "${_name}")
        endif()
    endif()
endforeach()

# Central compiled registration. This is the only place that names broker
# adapters; hosts call vc::brokers::registerBuiltInBrokers().
add_library(venom_broker_registry STATIC
    "${CMAKE_CURRENT_SOURCE_DIR}/BrokerRegistration.cpp")
target_compile_features(venom_broker_registry PUBLIC cxx_std_20)
target_include_directories(venom_broker_registry
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
        "${CMAKE_CURRENT_SOURCE_DIR}")
if(_venom_broker_targets)
    target_link_libraries(venom_broker_registry PUBLIC ${_venom_broker_targets})
endif()

add_library(venom_brokers INTERFACE)
target_link_libraries(venom_brokers INTERFACE venom_broker_registry)
if(_venom_broker_targets)
    target_link_libraries(venom_brokers INTERFACE ${_venom_broker_targets})
endif()
