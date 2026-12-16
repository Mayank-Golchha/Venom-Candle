#include "order_book.hpp"
#include "liquidity_history.hpp"
#include "heatmap_renderer.hpp"

#include <GL/glew.h>
#include <GLFW/glfw3.h>

#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <random>
#include <thread>
#include <vector>

using namespace liquidity;
using Clock = std::chrono::steady_clock;

namespace {

constexpr uint32_t TOKEN = 2885;
constexpr uint64_t INITIAL_PRICE_TICK = 100000;   // Rs 5000.00 at 5 paise/tick
constexpr size_t   HISTORY_COLUMNS = 512;
constexpr size_t   HISTORY_LEVELS = TOTAL_LEVELS; // 2048 ticks
constexpr uint64_t ORIGIN_TICK = INITIAL_PRICE_TICK - (HISTORY_LEVELS / 2);
constexpr uint64_t SAMPLE_INTERVAL_NS = 16'666'667ULL; // ~60 Hz columns

struct SimOrder {
    uint64_t id;
    int64_t tick;
    uint32_t quantity;
    Side side;
};

void glfwErrorCallback(int error, const char* description) {
    std::fprintf(stderr, "GLFW error %d: %s\n", error, description);
}

void runProducer(
    LiquidityHistory& history,
    std::atomic<bool>& running,
    std::atomic<uint64_t>& totalEvents,
    std::atomic<uint64_t>& openOrders,
    std::atomic<int64_t>& currentMidTick
) {
    OrderBookEngine engine(TOKEN, 1 << 20, INITIAL_PRICE_TICK);
    LiquiditySampler sampler(history, SAMPLE_INTERVAL_NS);

    std::mt19937_64 rng(42);
    std::vector<SimOrder> active;
    active.reserve(32'000);

    uint64_t nextOrderId = 1;
    int64_t fairTick = static_cast<int64_t>(INITIAL_PRICE_TICK);
    uint64_t localEvents = 0;

    auto cancelIfCrossed = [&](size_t idx, uint64_t nowNs) -> bool {
        const SimOrder& ord = active[idx];
        const bool crossed = (ord.side == Side::Bid && ord.tick >= fairTick) ||
                             (ord.side == Side::Ask && ord.tick <= fairTick);
        if (!crossed)
            return false;

        MarketEvent ev{};
        ev.timestampNs = nowNs;
        ev.token = TOKEN;
        ev.type = MessageType::Trade;
        ev.orderId = ord.id;
        ev.side = ord.side;
        ev.pricePaise = static_cast<uint32_t>(ord.tick) * TICKSIZE_PAISE;
        ev.quantity = ord.quantity;
        engine.apply(ev);
        ++localEvents;

        if (idx + 1 != active.size())
            active[idx] = active.back();
        active.pop_back();
        return true;
    };

    while (running.load(std::memory_order_relaxed)) {
        for (int b = 0; b < 256; ++b) {
            const uint64_t nowNs = static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(
                    Clock::now().time_since_epoch()
                ).count()
            );

            // Random walk in fairTick; sweep crossed resting orders on move
            if ((rng() & 511) == 0) {
                const int64_t step = static_cast<int64_t>(rng() % 3) - 1;
                if (step != 0) {
                    fairTick = std::clamp<int64_t>(
                        fairTick + step,
                        static_cast<int64_t>(ORIGIN_TICK + 128),
                        static_cast<int64_t>(ORIGIN_TICK + HISTORY_LEVELS - 128)
                    );
                    for (size_t i = 0; i < active.size();) {
                        if (!cancelIfCrossed(i, nowNs))
                            ++i;
                    }
                }
            }

            MarketEvent e{};
            e.timestampNs = nowNs;
            e.token = TOKEN;

            const uint64_t choice = rng() % 100;
            const bool isNew = active.size() < 1500 || (active.size() < 12'000 && choice < 45);

            if (isNew) {
                e.type = MessageType::New;
                e.orderId = nextOrderId++;
                e.side = (rng() & 1) ? Side::Bid : Side::Ask;

                // Place orders strictly outside fairTick with realistic depth & walls
                int64_t offset = 1 + static_cast<int64_t>(rng() % 75);
                if (rng() % 5 == 0) {
                    // Cluster resting liquidity walls on round 10-tick levels
                    offset = 10 * (1 + static_cast<int64_t>(rng() % 7));
                }
                const int64_t tick = (e.side == Side::Bid)
                    ? (fairTick - offset)
                    : (fairTick + offset);

                e.pricePaise = static_cast<uint32_t>(tick) * TICKSIZE_PAISE;
                const bool isWall = (offset % 10 == 0) && (rng() % 3 == 0);
                e.quantity = isWall
                    ? (600 + static_cast<uint32_t>(rng() % 2400))
                    : (10 + static_cast<uint32_t>(rng() % 180));

                if (engine.apply(e)) {
                    active.push_back({e.orderId, tick, e.quantity, e.side});
                }
            } else {
                const size_t sel = static_cast<size_t>(rng() % active.size());
                SimOrder& ord = active[sel];
                e.orderId = ord.id;
                e.side = ord.side;

                if (choice < 65) {
                    e.type = MessageType::Modify;
                    const int64_t offset = 1 + static_cast<int64_t>(rng() % 75);
                    const int64_t tick = (ord.side == Side::Bid)
                        ? (fairTick - offset)
                        : (fairTick + offset);
                    e.pricePaise = static_cast<uint32_t>(tick) * TICKSIZE_PAISE;
                    e.quantity = 10 + static_cast<uint32_t>(rng() % 250);
                    if (engine.apply(e)) {
                        ord.tick = tick;
                        ord.quantity = e.quantity;
                    }
                } else {
                    e.type = MessageType::Cancel;
                    e.pricePaise = static_cast<uint32_t>(ord.tick) * TICKSIZE_PAISE;
                    e.quantity = ord.quantity;
                    if (engine.apply(e)) {
                        if (sel + 1 != active.size())
                            active[sel] = active.back();
                        active.pop_back();
                    }
                }
            }

            ++localEvents;
        }

        const uint64_t sampleNs = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                Clock::now().time_since_epoch()
            ).count()
        );
        sampler.captureIfDue(sampleNs, engine);

        totalEvents.store(localEvents, std::memory_order_relaxed);
        openOrders.store(engine.openOrderCount(), std::memory_order_relaxed);
        currentMidTick.store(fairTick, std::memory_order_relaxed);

        std::this_thread::sleep_for(std::chrono::microseconds(250));
    }
}

} // namespace

int main() {
    glfwSetErrorCallback(glfwErrorCallback);
    if (!glfwInit())
        return 1;

    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);

    GLFWwindow* window = glfwCreateWindow(1440, 860, "NSE Liquidity Heatmap (GPU)", nullptr, nullptr);
    if (!window) {
        glfwTerminate();
        return 1;
    }

    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);

    glewExperimental = GL_TRUE;
    if (glewInit() != GLEW_OK) {
        std::fprintf(stderr, "Failed to initialize GLEW\n");
        glfwDestroyWindow(window);
        glfwTerminate();
        return 1;
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::StyleColorsDark();

    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init("#version 330 core");

    LiquidityHistory history(HISTORY_COLUMNS, HISTORY_LEVELS, ORIGIN_TICK);
    HeatmapRenderer renderer;
    if (!renderer.init(static_cast<uint32_t>(HISTORY_COLUMNS), static_cast<uint32_t>(HISTORY_LEVELS))) {
        std::fprintf(stderr, "Failed to initialize HeatmapRenderer\n");
        return 1;
    }

    std::atomic<bool> running{true};
    std::atomic<uint64_t> totalEvents{0};
    std::atomic<uint64_t> openOrders{0};
    std::atomic<int64_t> currentMidTick{static_cast<int64_t>(INITIAL_PRICE_TICK)};

    std::thread producer(
        runProducer,
        std::ref(history),
        std::ref(running),
        std::ref(totalEvents),
        std::ref(openOrders),
        std::ref(currentMidTick)
    );

    int scaleMax = 15000;
    bool autoScale = true;
    float opacity = 0.95f;
    bool autoCenter = true;

    while (!glfwWindowShouldClose(window)) {
        glfwPollEvents();

        renderer.sync(history);
        renderer.setAutoScale(autoScale);
        renderer.setScaleMax(static_cast<uint32_t>(scaleMax));
        renderer.setOpacity(opacity);
        renderer.setAutoCenter(autoCenter);

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();

        // Controls window
        ImGui::SetNextWindowPos(ImVec2(16, 16), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(340, 225), ImGuiCond_FirstUseEver);
        ImGui::Begin("NSE Heatmap Controls");
        ImGui::Text("FPS: %.1f", ImGui::GetIO().Framerate);
        ImGui::Text("Events: %llu", static_cast<unsigned long long>(totalEvents.load(std::memory_order_relaxed)));
        ImGui::Text("Open Orders: %llu", static_cast<unsigned long long>(openOrders.load(std::memory_order_relaxed)));
        ImGui::Text("Columns: %u / %u", renderer.columnCount(), renderer.capacity());
        ImGui::Text("Effective Scale Max: %u", renderer.effectiveScaleMax());
        ImGui::Separator();
        ImGui::Checkbox("Auto-Scale Contrast", &autoScale);
        if (!autoScale) {
            ImGui::SliderInt("Scale Max Qty", &scaleMax, 500, 100000);
        }
        ImGui::SliderFloat("Opacity", &opacity, 0.1f, 1.0f);
        ImGui::Checkbox("Auto-Center BBO", &autoCenter);
        ImGui::SameLine();
        if (ImGui::Button("Reset View")) {
            autoCenter = true;
            renderer.resetView();
        }
        ImGui::End();

        // Main GPU Heatmap window
        ImGui::SetNextWindowPos(ImVec2(16, 250), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(1400, 590), ImGuiCond_FirstUseEver);
        renderer.draw("NSE Order Book Liquidity Heatmap", static_cast<int64_t>(ORIGIN_TICK), TICKSIZE_PAISE, 520.0f);

        ImGui::Render();
        int displayW = 0, displayH = 0;
        glfwGetFramebufferSize(window, &displayW, &displayH);
        glViewport(0, 0, displayW, displayH);
        glClearColor(0.05f, 0.06f, 0.08f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

        glfwSwapBuffers(window);
    }

    running.store(false, std::memory_order_relaxed);
    if (producer.joinable())
        producer.join();

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();

    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
}
