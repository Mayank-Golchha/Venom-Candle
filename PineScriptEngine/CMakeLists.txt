cmake_minimum_required(VERSION 3.20)
project(pinescript LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

add_library(pine STATIC
  src/diagnostic.cpp
  src/token.cpp
  src/lexer.cpp
  src/ast.cpp
  src/parser.cpp
  src/value.cpp
  src/compiler.cpp
  src/engine.cpp
  src/builtins.cpp
  src/typecheck.cpp
)

target_include_directories(pine PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(pine PUBLIC cxx_std_20)

if(MSVC)
  target_compile_options(pine PRIVATE /W4 /permissive-)
else()
  target_compile_options(pine PRIVATE -Wall -Wextra -Wpedantic)
endif()

option(PINE_BUILD_TESTS "Build the Pine Script test suite" ON)
option(PINE_BUILD_TOOLS "Build the pine-run command line tool" ON)

if(PINE_BUILD_TESTS)
  enable_testing()

  function(pine_add_test target)
    add_executable(${target} tests/test_main.cpp ${ARGN})
    target_link_libraries(${target} PRIVATE pine)
    if(MSVC)
      target_compile_options(${target} PRIVATE /W4 /permissive-)
    else()
      target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME ${target} COMMAND ${target})
  endfunction()

  pine_add_test(pine_lexer_tests tests/test_lexer.cpp)
  pine_add_test(pine_parser_tests tests/test_parser.cpp)
  pine_add_test(pine_runtime_tests tests/test_runtime.cpp)
  pine_add_test(pine_builtin_tests tests/test_builtins.cpp)
  pine_add_test(pine_extended_tests tests/test_extended.cpp)
endif()

if(PINE_BUILD_TOOLS)
  add_executable(pine-run tools/pine_run.cpp)
  target_link_libraries(pine-run PRIVATE pine)
endif()
