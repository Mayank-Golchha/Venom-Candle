cmake_minimum_required(VERSION 3.20)
project(liquidity_heatmap LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# --- Dependencies for GPU Heatmap UI ---
find_package(OpenGL REQUIRED)
find_package(glfw3 CONFIG REQUIRED)
find_package(GLEW REQUIRED)
find_package(Threads REQUIRED)

# --- Dear ImGui static library ---
set(IMGUI_DIR "${CMAKE_CURRENT_SOURCE_DIR}/external/imgui")
add_library(imgui STATIC
    "${IMGUI_DIR}/imgui.cpp"
    "${IMGUI_DIR}/imgui_draw.cpp"
    "${IMGUI_DIR}/imgui_tables.cpp"
    "${IMGUI_DIR}/imgui_widgets.cpp"
    "${IMGUI_DIR}/backends/imgui_impl_glfw.cpp"
    "${IMGUI_DIR}/backends/imgui_impl_opengl3.cpp"
)
target_include_directories(imgui PUBLIC
    "${IMGUI_DIR}"
    "${IMGUI_DIR}/backends"
)
target_link_libraries(imgui PUBLIC
    glfw
    OpenGL::GL
)

# --- Main GPU Liquidity Heatmap executable ---
add_executable(liquidity_heatmap
    src/heatmap_app.cpp
    src/heatmap_renderer.cpp
)
target_include_directories(liquidity_heatmap PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_link_libraries(liquidity_heatmap PRIVATE
    imgui
    GLEW::GLEW
    glfw
    OpenGL::GL
    Threads::Threads
)

if(WIN32)
    target_compile_definitions(liquidity_heatmap PRIVATE _WIN32_WINNT=0x0A00)
endif()

if(MSVC)
    target_compile_options(liquidity_heatmap PRIVATE /O2 /W4)
else()
    target_compile_options(liquidity_heatmap PRIVATE -O3 -march=native -Wall -Wextra)
endif()

# --- OrderBook benchmark target (uses unmodified include/temp.cpp) ---
add_executable(orderbook_bench
    include/temp.cpp
)
target_include_directories(orderbook_bench PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_link_libraries(orderbook_bench PRIVATE Threads::Threads)
if(MSVC)
    target_compile_options(orderbook_bench PRIVATE /O2 /W4)
else()
    target_compile_options(orderbook_bench PRIVATE -O3 -march=native -Wall -Wextra)
endif()

# --- Live Coinbase L3 WebSocket Liquidity Heatmap ---
find_package(Boost QUIET)
find_package(OpenSSL QUIET)
find_package(simdjson QUIET)
if(Boost_FOUND AND OpenSSL_FOUND AND simdjson_FOUND)
    add_executable(coinbase_l3_heatmap
        src/coinbase_l3_heatmap.cpp
        src/heatmap_renderer.cpp
    )
    target_include_directories(coinbase_l3_heatmap PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
    )
    target_link_libraries(coinbase_l3_heatmap PRIVATE
        imgui
        GLEW::GLEW
        glfw
        OpenGL::GL
        Boost::headers
        OpenSSL::SSL
        OpenSSL::Crypto
        simdjson::simdjson
        Threads::Threads
    )
    if(WIN32)
        target_link_libraries(coinbase_l3_heatmap PRIVATE ws2_32 mswsock crypt32)
        target_compile_definitions(coinbase_l3_heatmap PRIVATE _WIN32_WINNT=0x0A00 NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    if(MSVC)
        target_compile_options(coinbase_l3_heatmap PRIVATE /O2 /W4)
    else()
        target_compile_options(coinbase_l3_heatmap PRIVATE -O3 -march=native -Wall -Wextra)
    endif()
endif()
