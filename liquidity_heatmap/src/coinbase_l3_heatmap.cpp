#include "order_book.hpp"
#include "liquidity_history.hpp"
#include "heatmap_renderer.hpp"

#include <boost/asio/connect.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/ssl.hpp>
#include <boost/beast/websocket.hpp>
#include <boost/beast/websocket/ssl.hpp>
#include <simdjson.h>

#include <GL/glew.h>
#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace beast = boost::beast;
namespace http = beast::http;
namespace websocket = beast::websocket;
namespace net = boost::asio;
namespace ssl = net::ssl;
using tcp = net::ip::tcp;

using namespace liquidity;
using Clock = std::chrono::steady_clock;

namespace {

constexpr uint32_t TOKEN = 1;
constexpr size_t   HISTORY_COLUMNS = 512;
constexpr size_t   HISTORY_LEVELS = TOTAL_LEVELS; // 2048
constexpr uint64_t SAMPLE_INTERVAL_NS = 100'000'000ULL; // 100 ms per heatmap column
constexpr double   QTY_SCALE = 10000.0; // 1 unit = 0.0001 base asset

struct FeedStats {
    std::atomic<bool> running{true};
    std::atomic<bool> connected{false};
    std::atomic<bool> snapshotLoaded{false};
    std::atomic<uint64_t> eventsTotal{0};
    std::atomic<uint64_t> openOrders{0};
    std::atomic<uint64_t> snapshotSeq{0};
    std::atomic<int64_t> originTick{0};
    std::atomic<int64_t> bestBidTick{0};
    std::atomic<int64_t> bestAskTick{0};
    std::mutex statusMutex;
    std::string statusText = "Initializing...";
};

void setStatus(FeedStats& stats, std::string msg) {
    std::lock_guard<std::mutex> lk(stats.statusMutex);
    stats.statusText = std::move(msg);
}

// Fast 64-bit FNV-1a hash of Coinbase UUID string, guaranteed != 0.
uint64_t hashOrderId(std::string_view uuid) noexcept {
    uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : uuid) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    return h == 0 ? 1ULL : h;
}

uint32_t parseScaledQty(std::string_view sv) noexcept {
    if (sv.empty()) return 0;
    char buf[64];
    const size_t n = std::min(sv.size(), sizeof(buf) - 1);
    std::memcpy(buf, sv.data(), n);
    buf[n] = '\0';
    const double val = std::strtod(buf, nullptr);
    if (val <= 0.0) return 0;
    const double scaled = std::round(val * QTY_SCALE);
    if (scaled < 1.0) return 1;
    if (scaled > 4'000'000'000.0) return 4'000'000'000U;
    return static_cast<uint32_t>(scaled);
}

uint64_t parsePriceTick(std::string_view sv, double ticksPerDollar) noexcept {
    if (sv.empty()) return 0;
    char buf[64];
    const size_t n = std::min(sv.size(), sizeof(buf) - 1);
    std::memcpy(buf, sv.data(), n);
    buf[n] = '\0';
    const double px = std::strtod(buf, nullptr);
    if (px <= 0.0) return 0;
    const double t = std::round(px * ticksPerDollar);
    return t >= 1.0 ? static_cast<uint64_t>(t) : 1ULL;
}

uint64_t nowNs() noexcept {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            Clock::now().time_since_epoch()
        ).count()
    );
}

bool fetchRestSnapshot(
    const std::string& productId,
    std::string& outJson,
    std::string& errOut
) {
    try {
        net::io_context ioc;
        ssl::context ctx(ssl::context::tlsv12_client);
        ctx.set_default_verify_paths();
        ctx.set_verify_mode(ssl::verify_none);

        tcp::resolver resolver(ioc);
        beast::ssl_stream<beast::tcp_stream> stream(ioc, ctx);

        const std::string host = "api.exchange.coinbase.com";
        if (!SSL_set_tlsext_host_name(stream.native_handle(), host.c_str())) {
            errOut = "SSL SNI setup failed";
            return false;
        }

        auto const results = resolver.resolve(host, "443");
        beast::get_lowest_layer(stream).connect(results);
        stream.handshake(ssl::stream_base::client);

        const std::string target = "/products/" + productId + "/book?level=3";
        http::request<http::string_body> req{http::verb::get, target, 11};
        req.set(http::field::host, host);
        req.set(http::field::user_agent, "liquidity_heatmap/1.0");

        http::write(stream, req);

        beast::flat_buffer buffer;
        http::response_parser<http::string_body> parser;
        parser.body_limit(64 * 1024 * 1024); // L3 snapshots can be several MB
        http::read(stream, buffer, parser);

        outJson = std::move(parser.get().body());

        beast::error_code ec;
        stream.shutdown(ec);
        return parser.get().result() == http::status::ok;
    } catch (const std::exception& ex) {
        errOut = ex.what();
        return false;
    }
}

void applyL3Message(
    simdjson::ondemand::object& obj,
    OrderBookEngine& engine,
    double ticksPerDollar,
    uint64_t tsNs,
    uint64_t& eventsCounter
) {
    std::string_view typeSv;
    if (obj["type"].get_string().get(typeSv) != simdjson::SUCCESS)
        return;

    MarketEvent ev{};
    ev.timestampNs = tsNs;
    ev.token = TOKEN;

    std::string_view sideSv;
    if (obj["side"].get_string().get(sideSv) == simdjson::SUCCESS) {
        ev.side = (sideSv == "buy") ? Side::Bid : Side::Ask;
    }

    std::string_view priceSv;
    uint64_t tick = 0;
    if (obj["price"].get_string().get(priceSv) == simdjson::SUCCESS) {
        tick = parsePriceTick(priceSv, ticksPerDollar);
        ev.pricePaise = static_cast<uint32_t>(tick) * TICKSIZE_PAISE;
    }

    if (typeSv == "open") {
        std::string_view orderIdSv, remSv;
        if (obj["order_id"].get_string().get(orderIdSv) != simdjson::SUCCESS) return;
        if (obj["remaining_size"].get_string().get(remSv) != simdjson::SUCCESS) return;
        ev.type = MessageType::New;
        ev.orderId = hashOrderId(orderIdSv);
        ev.quantity = parseScaledQty(remSv);
        if (ev.quantity > 0 && tick > 0 && engine.apply(ev)) {
            ++eventsCounter;
        }
    } else if (typeSv == "change") {
        std::string_view orderIdSv, newSizeSv;
        if (obj["order_id"].get_string().get(orderIdSv) != simdjson::SUCCESS) return;
        if (obj["new_size"].get_string().get(newSizeSv) != simdjson::SUCCESS) return;
        ev.type = MessageType::Modify;
        ev.orderId = hashOrderId(orderIdSv);
        ev.quantity = parseScaledQty(newSizeSv);
        if (ev.quantity > 0 && tick > 0 && engine.apply(ev)) {
            ++eventsCounter;
        }
    } else if (typeSv == "done") {
        std::string_view orderIdSv;
        if (obj["order_id"].get_string().get(orderIdSv) != simdjson::SUCCESS) return;
        ev.type = MessageType::Cancel;
        ev.orderId = hashOrderId(orderIdSv);
        if (engine.apply(ev)) {
            ++eventsCounter;
        }
    } else if (typeSv == "match") {
        std::string_view makerIdSv, sizeSv;
        if (obj["maker_order_id"].get_string().get(makerIdSv) != simdjson::SUCCESS) return;
        if (obj["size"].get_string().get(sizeSv) != simdjson::SUCCESS) return;
        ev.type = MessageType::Trade;
        ev.orderId = hashOrderId(makerIdSv);
        ev.quantity = parseScaledQty(sizeSv);
        if (ev.quantity > 0 && tick > 0 && engine.apply(ev)) {
            ++eventsCounter;
        }
    }
}

void runCoinbaseFeed(
    const std::string& productId,
    double ticksPerDollar,
    std::unique_ptr<LiquidityHistory>& historyPtr,
    std::atomic<bool>& historyReady,
    FeedStats& stats
) {
    while (stats.running.load(std::memory_order_relaxed)) {
        try {
            setStatus(stats, "Connecting to Coinbase WS...");
            net::io_context ioc;
            ssl::context ctx(ssl::context::tlsv12_client);
            ctx.set_default_verify_paths();
            ctx.set_verify_mode(ssl::verify_none);

            tcp::resolver resolver(ioc);
            websocket::stream<beast::ssl_stream<beast::tcp_stream>> ws(ioc, ctx);

            const std::string host = "ws-feed.exchange.coinbase.com";
            if (!SSL_set_tlsext_host_name(ws.next_layer().native_handle(), host.c_str())) {
                setStatus(stats, "WS SSL SNI failed");
                std::this_thread::sleep_for(std::chrono::seconds(2));
                continue;
            }

            auto const results = resolver.resolve(host, "443");
            beast::get_lowest_layer(ws).connect(results);
            ws.next_layer().handshake(ssl::stream_base::client);
            ws.set_option(websocket::stream_base::decorator([](websocket::request_type& req) {
                req.set(http::field::user_agent, "liquidity_heatmap/1.0");
            }));
            ws.handshake(host, "/");

            // const std::string subMsg =
                // "{\"type\":\"subscribe\",\"product_ids\":[\"" + productId +
                // "\"],\"channels\":[\"full\"]}";
            const std::string subMsg = "{\"type\":\"subscribe\",\"product_ids\":[\"" + productId + "\"],\"channels\":[\"full\",\"heartbeat\"]}";
            // ws.write(net::buffer(subMsg));
            // stats.connected.store(true, std::memory_order_relaxed);
            // setStatus(stats, "Fetching REST L3 snapshot...");
            ws.write(net::buffer(subMsg));
setStatus(stats, "WebSocket connected; waiting for subscription confirmation...");

            // Fetch REST L3 snapshot in background while buffering initial WS messages
            std::string snapshotJson;
            std::string snapErr;
            std::atomic<bool> snapDone{false};
            bool snapOk = false;
            std::thread snapThread([&]() {
                snapOk = fetchRestSnapshot(productId, snapshotJson, snapErr);
                snapDone.store(true, std::memory_order_release);
            });

            std::vector<std::string> buffered;
            buffered.reserve(4096);
            beast::flat_buffer wsBuf;
            while (!snapDone.load(std::memory_order_acquire) && stats.running.load(std::memory_order_relaxed)) {
                wsBuf.clear();
                ws.read(wsBuf);
                buffered.emplace_back(beast::buffers_to_string(wsBuf.data()));
            }
            if (snapThread.joinable()) snapThread.join();

            if (!stats.running.load(std::memory_order_relaxed))
                break;

            simdjson::ondemand::parser parser;
            uint64_t initialCenterTick = 95000;
            uint64_t snapSeq = 0;

            if (snapOk && !snapshotJson.empty()) {
                simdjson::padded_string paddedSnap(snapshotJson);
                auto doc = parser.iterate(paddedSnap);
                uint64_t seqVal = 0;
                if (doc["sequence"].get_uint64().get(seqVal) == simdjson::SUCCESS) {
                    snapSeq = seqVal;
                }
                // Determine center tick from top of book
                double bestBidPx = 0.0, bestAskPx = 0.0;
                auto bidsArr = doc["bids"].get_array();
                for (auto entry : bidsArr) {
                    auto arr = entry.get_array();
                    auto it = arr.begin();
                    std::string_view pxSv;
                    if ((*it).get_string().get(pxSv) == simdjson::SUCCESS) {
                        bestBidPx = std::strtod(std::string(pxSv).c_str(), nullptr);
                    }
                    break;
                }
                auto asksArr = doc["asks"].get_array();
                for (auto entry : asksArr) {
                    auto arr = entry.get_array();
                    auto it = arr.begin();
                    std::string_view pxSv;
                    if ((*it).get_string().get(pxSv) == simdjson::SUCCESS) {
                        bestAskPx = std::strtod(std::string(pxSv).c_str(), nullptr);
                    }
                    break;
                }
                if (bestBidPx > 0.0 && bestAskPx > 0.0) {
                    initialCenterTick = static_cast<uint64_t>(
                        std::llround(((bestBidPx + bestAskPx) * 0.5) * ticksPerDollar)
                    );
                }
            } else {
                setStatus(stats, "Snapshot failed (" + snapErr + "), streaming live deltas...");
            }

            const int64_t originTick = static_cast<int64_t>(initialCenterTick) - static_cast<int64_t>(HISTORY_LEVELS / 2);
            stats.originTick.store(originTick, std::memory_order_relaxed);
            stats.snapshotSeq.store(snapSeq, std::memory_order_relaxed);

            if (!historyReady.load(std::memory_order_acquire)) {
                historyPtr = std::make_unique<LiquidityHistory>(
                    HISTORY_COLUMNS,
                    HISTORY_LEVELS,
                    static_cast<uint64_t>(originTick)
                );
                historyReady.store(true, std::memory_order_release);
            }

            OrderBookEngine engine(TOKEN, 1 << 20, initialCenterTick);
            LiquiditySampler sampler(*historyPtr, SAMPLE_INTERVAL_NS);
            uint64_t localEvents = stats.eventsTotal.load(std::memory_order_relaxed);

            // Populate engine from REST L3 snapshot
            if (snapOk && !snapshotJson.empty()) {
                simdjson::padded_string paddedSnap(snapshotJson);
                auto doc = parser.iterate(paddedSnap);
                const uint64_t ts = nowNs();

                auto loadSide = [&](const char* key, Side side) {
                    auto arr = doc[key].get_array();
                    for (auto entry : arr) {
                        auto tup = entry.get_array();
                        auto it = tup.begin();
                        std::string_view pxSv, szSv, idSv;
                        if ((*it).get_string().get(pxSv) != simdjson::SUCCESS) continue;
                        ++it;
                        if ((*it).get_string().get(szSv) != simdjson::SUCCESS) continue;
                        ++it;
                        if ((*it).get_string().get(idSv) != simdjson::SUCCESS) continue;

                        const uint64_t tick = parsePriceTick(pxSv, ticksPerDollar);
                        const uint32_t qty = parseScaledQty(szSv);
                        if (tick == 0 || qty == 0) continue;

                        MarketEvent ev{};
                        ev.timestampNs = ts;
                        ev.token = TOKEN;
                        ev.type = MessageType::New;
                        ev.side = side;
                        ev.orderId = hashOrderId(idSv);
                        ev.pricePaise = static_cast<uint32_t>(tick) * TICKSIZE_PAISE;
                        ev.quantity = qty;
                        if (engine.apply(ev)) ++localEvents;
                    }
                };
                loadSide("bids", Side::Bid);
                loadSide("asks", Side::Ask);
                stats.snapshotLoaded.store(true, std::memory_order_relaxed);
            }

            // Replay buffered WS messages with sequence > snapSeq
            for (const std::string& raw : buffered) {
                simdjson::padded_string p(raw);
                simdjson::ondemand::document doc;
                if (parser.iterate(p).get(doc) != simdjson::SUCCESS) continue;
                simdjson::ondemand::object obj;
                if (doc.get_object().get(obj) != simdjson::SUCCESS) continue;
                uint64_t seq = 0;
                if (obj["sequence"].get_uint64().get(seq) == simdjson::SUCCESS && seq <= snapSeq)
                    continue;
                applyL3Message(obj, engine, ticksPerDollar, nowNs(), localEvents);
            }
            buffered.clear();

            setStatus(stats, "Live L3 stream (" + productId + ")");

            // Main WebSocket read loop
            while (stats.running.load(std::memory_order_relaxed)) {
                wsBuf.clear();
                ws.read(wsBuf);
                const auto span = beast::buffers_to_string(wsBuf.data());
                simdjson::padded_string p(span);
                simdjson::ondemand::document doc;
                if (parser.iterate(p).get(doc) == simdjson::SUCCESS) {
                    simdjson::ondemand::object obj;
                    if (doc.get_object().get(obj) == simdjson::SUCCESS) {
                        uint64_t seq = 0;
                        if (obj["sequence"].get_uint64().get(seq) != simdjson::SUCCESS || seq > snapSeq) {
                            applyL3Message(obj, engine, ticksPerDollar, nowNs(), localEvents);
                        }
                    }
                }

                const uint64_t ts = nowNs();
                if (sampler.captureIfDue(ts, engine)) {
                    const OrderBook& bk = engine.book();
                    const int bb = bk.bestBidIndex();
                    const int ba = bk.bestAskIndex();
                    stats.bestBidTick.store(bb >= 0 ? bk.baseTick + bb : 0, std::memory_order_relaxed);
                    stats.bestAskTick.store(ba >= 0 ? bk.baseTick + ba : 0, std::memory_order_relaxed);
                }

                stats.eventsTotal.store(localEvents, std::memory_order_relaxed);
                stats.openOrders.store(engine.openOrderCount(), std::memory_order_relaxed);
            }

            beast::error_code ec;
            ws.close(websocket::close_code::normal, ec);
        } catch (const std::exception& ex) {
            stats.connected.store(false, std::memory_order_relaxed);
            setStatus(stats, std::string("Reconnecting after error: ") + ex.what());
            std::this_thread::sleep_for(std::chrono::seconds(2));
        }
    }
}

void glfwErrorCallback(int error, const char* description) {
    std::fprintf(stderr, "GLFW error %d: %s\n", error, description);
}

} // namespace

int main(int argc, char** argv) {
    std::string productId = "BTC-USD";
    double ticksPerDollar = 1.0; // $1.00 per tick for BTC-USD; use 10.0 for ETH-USD

    if (argc >= 2) productId = argv[1];
    if (argc >= 3) ticksPerDollar = std::max(0.01, std::strtod(argv[2], nullptr));
    else if (productId.rfind("BTC", 0) != 0) ticksPerDollar = 10.0;

    const int32_t displayTickPaise = static_cast<int32_t>(std::llround(100.0 / ticksPerDollar));

    glfwSetErrorCallback(glfwErrorCallback);
    if (!glfwInit())
        return 1;

    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);

    const std::string title = "Coinbase L3 Liquidity Heatmap - " + productId;
    GLFWwindow* window = glfwCreateWindow(1440, 860, title.c_str(), nullptr, nullptr);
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

    HeatmapRenderer renderer;
    if (!renderer.init(static_cast<uint32_t>(HISTORY_COLUMNS), static_cast<uint32_t>(HISTORY_LEVELS))) {
        std::fprintf(stderr, "Failed to initialize HeatmapRenderer\n");
        return 1;
    }

    std::unique_ptr<LiquidityHistory> historyPtr;
    std::atomic<bool> historyReady{false};
    FeedStats stats;

    std::thread feedThread(
        runCoinbaseFeed,
        productId,
        ticksPerDollar,
        std::ref(historyPtr),
        std::ref(historyReady),
        std::ref(stats)
    );

    int scaleMax = 50000;
    bool autoScale = true;
    float opacity = 0.95f;
    bool autoCenter = true;

    while (!glfwWindowShouldClose(window)) {
        glfwPollEvents();

        if (historyReady.load(std::memory_order_acquire) && historyPtr) {
            renderer.sync(*historyPtr);
        }
        renderer.setAutoScale(autoScale);
        renderer.setScaleMax(static_cast<uint32_t>(scaleMax));
        renderer.setOpacity(opacity);
        renderer.setAutoCenter(autoCenter);

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();

        std::string statusCopy;
        {
            std::lock_guard<std::mutex> lk(stats.statusMutex);
            statusCopy = stats.statusText;
        }

        const int64_t bbTick = stats.bestBidTick.load(std::memory_order_relaxed);
        const int64_t baTick = stats.bestAskTick.load(std::memory_order_relaxed);
        const double bbPx = static_cast<double>(bbTick) / ticksPerDollar;
        const double baPx = static_cast<double>(baTick) / ticksPerDollar;

        ImGui::SetNextWindowPos(ImVec2(16, 16), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(390, 245), ImGuiCond_FirstUseEver);
        ImGui::Begin("Coinbase L3 Feed Controls");
        ImGui::Text("Product: %s  |  FPS: %.1f", productId.c_str(), ImGui::GetIO().Framerate);
        ImGui::Text("Status: %s", statusCopy.c_str());
        ImGui::Text("L3 Events: %llu  |  Open Orders: %llu",
            static_cast<unsigned long long>(stats.eventsTotal.load(std::memory_order_relaxed)),
            static_cast<unsigned long long>(stats.openOrders.load(std::memory_order_relaxed)));
        if (bbTick > 0 && baTick > 0) {
            ImGui::Text("BBO: %.2f / %.2f  (Spread: %.2f)", bbPx, baPx, baPx - bbPx);
        }
        ImGui::Text("Columns: %u / %u  |  Scale Max: %u",
            renderer.columnCount(), renderer.capacity(), renderer.effectiveScaleMax());
        ImGui::Separator();
        ImGui::Checkbox("Auto-Scale Contrast", &autoScale);
        if (!autoScale) {
            ImGui::SliderInt("Scale Max (0.0001 units)", &scaleMax, 1000, 500000);
        }
        ImGui::SliderFloat("Opacity", &opacity, 0.1f, 1.0f);
        ImGui::Checkbox("Auto-Center BBO", &autoCenter);
        ImGui::SameLine();
        if (ImGui::Button("Reset View")) {
            autoCenter = true;
            renderer.resetView();
        }
        ImGui::End();

        ImGui::SetNextWindowPos(ImVec2(16, 272), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(1400, 570), ImGuiCond_FirstUseEver);
        const int64_t originTick = stats.originTick.load(std::memory_order_relaxed);
        renderer.draw(
            "Coinbase Live L3 Liquidity Heatmap",
            originTick,
            displayTickPaise,
            500.0f
        );

        ImGui::Render();
        int displayW = 0, displayH = 0;
        glfwGetFramebufferSize(window, &displayW, &displayH);
        glViewport(0, 0, displayW, displayH);
        glClearColor(0.05f, 0.06f, 0.08f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

        glfwSwapBuffers(window);
    }

    stats.running.store(false, std::memory_order_relaxed);
    if (feedThread.joinable())
        feedThread.join();

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();

    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
}
