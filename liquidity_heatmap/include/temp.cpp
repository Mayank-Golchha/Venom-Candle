
#include "order_book.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <random>
#include <vector>
#include <string>
#include <thread>
#include <numeric>

using namespace liquidity;
using Clock = std::chrono::steady_clock;

constexpr uint32_t TOKEN = 2885;
constexpr uint64_t INITIAL_PRICE_TICK = 100000;
constexpr uint64_t PRICE_TICK_RANGE = 100;

struct SimOrder {
    uint64_t id;
    uint32_t priceTicks;
    uint32_t quantity;
    Side side;
};

static uint64_t percentile(std::vector<uint64_t>& values, double p) {
    if (values.empty()) return 0;
    std::sort(values.begin(), values.end());
    size_t index = static_cast<size_t>(
        p * static_cast<double>(values.size() - 1)
    );
    return values[index];
}

int main(int argc, char** argv) {
    uint64_t targetRate = 1'000'000;
    uint64_t durationSeconds = 10;
    bool printEvents = false;
    bool measureLatency = true;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];

        if (arg == "--rate" && i + 1 < argc)
            targetRate = std::strtoull(argv[++i], nullptr, 10);
        else if (arg == "--seconds" && i + 1 < argc)
            durationSeconds = std::strtoull(argv[++i], nullptr, 10);
        else if (arg == "--print")
            printEvents = true;
        else if (arg == "--no-latency")
            measureLatency = false;
    }

    if (durationSeconds == 0) {
        std::cerr << "Duration must be > 0\n";
        return 1;
    }

    // One engine per instrument.
    OrderBookEngine engine(
        TOKEN,
        1 << 20,
        INITIAL_PRICE_TICK
    );

    std::mt19937_64 rng(123456789);

    std::vector<SimOrder> active;
    active.reserve(700'000);

    std::vector<uint64_t> latencies;
    latencies.reserve(100'000);

    uint64_t nextOrderId = 1;
    uint64_t generated = 0;
    uint64_t accepted = 0;
    uint64_t rejected = 0;

    uint64_t newCount = 0;
    uint64_t modifyCount = 0;
    uint64_t cancelCount = 0;

    constexpr uint64_t BATCH_SIZE = 4096;
    constexpr uint64_t LATENCY_SAMPLE_MASK = 255;

    const auto start = Clock::now();
    const auto end = start + std::chrono::seconds(durationSeconds);

    while (Clock::now() < end) {
        MarketEvent e{};

        // e.sequence; // Not a MarketEvent field; sequence is maintained separately.

        e.timestampNs = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                Clock::now().time_since_epoch()
            ).count()
        );

        e.token = TOKEN;

        const uint64_t choice = rng() % 100;

        // 40% New, 20% Modify, 40% Cancel.
        const bool isNew = active.empty() || choice < 40;

        size_t selectedIndex = 0;

        if (isNew) {
            e.type = MessageType::New;
            e.orderId = nextOrderId++;
            e.side = (rng() & 1)
                ? Side::Bid
                : Side::Ask;

            e.pricePaise = static_cast<uint32_t>(
                (INITIAL_PRICE_TICK +
                 static_cast<int64_t>(rng() % (PRICE_TICK_RANGE * 2 + 1)) -
                 static_cast<int64_t>(PRICE_TICK_RANGE)) *
                TICKSIZE_PAISE
            );

            e.quantity = 1 + static_cast<uint32_t>(rng() % 1000);

        } else {
            selectedIndex = static_cast<size_t>(rng() % active.size());

            const SimOrder& order = active[selectedIndex];

            e.orderId = order.id;
            e.side = order.side;

            if (choice < 60) {
                e.type = MessageType::Modify;

                e.pricePaise = static_cast<uint32_t>(
                    (INITIAL_PRICE_TICK +
                     static_cast<int64_t>(rng() % (PRICE_TICK_RANGE * 2 + 1)) -
                     static_cast<int64_t>(PRICE_TICK_RANGE)) *
                    TICKSIZE_PAISE
                );

                e.quantity = 1 + static_cast<uint32_t>(rng() % 1000);

            } else {
                e.type = MessageType::Cancel;
                e.pricePaise = order.priceTicks * TICKSIZE_PAISE;
                e.quantity = order.quantity;
            }
        }

        bool success;

        // Sample one out of every 256 event latencies.
        if (measureLatency &&
            (generated & LATENCY_SAMPLE_MASK) == 0) {

            const auto before = Clock::now();
            success = engine.apply(e);
            const auto after = Clock::now();

            latencies.push_back(
                static_cast<uint64_t>(
                    std::chrono::duration_cast<std::chrono::nanoseconds>(
                        after - before
                    ).count()
                )
            );

        } else {
            success = engine.apply(e);
        }

        if (success) {
            ++accepted;

            if (e.type == MessageType::New) {
                active.push_back({
                    e.orderId,
                    e.pricePaise / TICKSIZE_PAISE,
                    e.quantity,
                    e.side
                });
                ++newCount;

            } else if (e.type == MessageType::Modify) {
                SimOrder& order = active[selectedIndex];

                order.priceTicks = e.pricePaise / TICKSIZE_PAISE;
                order.quantity = e.quantity;
                ++modifyCount;

            } else {
                // O(1) swap-and-pop deletion.
                if (selectedIndex + 1 != active.size())
                    active[selectedIndex] = active.back();

                active.pop_back();
                ++cancelCount;
            }

        } else {
            ++rejected;
        }

        if (printEvents && generated < 10) {
            std::cout
                << generated + 1 << ','
                << e.timestampNs << ','
                << static_cast<char>(e.type) << ','
                << e.orderId << ','
                << e.token << ','
                << (e.side == Side::Bid ? 'B' : 'S') << ','
                << e.pricePaise / TICKSIZE_PAISE << ','
                << e.quantity << '\n';
        }

        ++generated;

        // Pace in batches to avoid sleep overhead per event.
        if (targetRate != 0 &&
            (generated % BATCH_SIZE) == 0) {

            const auto target = start +
                std::chrono::duration_cast<Clock::duration>(
                    std::chrono::duration<double>(
                        static_cast<double>(generated) /
                        static_cast<double>(targetRate)
                    )
                );

            if (Clock::now() < target)
                std::this_thread::sleep_until(target);
        }
    }

    const double elapsed =
        std::chrono::duration<double>(
            Clock::now() - start
        ).count();

    std::cout << "\n========== BENCHMARK ==========\n";

    std::cout << "Generated: " << generated << '\n';
    std::cout << "Accepted: " << accepted << '\n';
    std::cout << "Rejected: " << rejected << '\n';

    std::cout << "\nEvent distribution:\n";
    std::cout << "New: " << newCount << '\n';
    std::cout << "Modify: " << modifyCount << '\n';
    std::cout << "Cancel: " << cancelCount << '\n';

    std::cout << "\nPerformance:\n";
    std::cout << "Elapsed: " << elapsed << " seconds\n";
    std::cout << "Actual throughput: "
              << static_cast<uint64_t>(generated / elapsed)
              << " events/sec\n";

    std::cout << "Accepted throughput: "
              << static_cast<uint64_t>(accepted / elapsed)
              << " events/sec\n";

    std::cout << "\nOrder book:\n";
    std::cout << "Active orders (generator): "
              << active.size() << '\n';

    std::cout << "Active orders (engine): "
              << engine.openOrderCount() << '\n';

    std::cout << "\nLatency (sampled):\n";
    if (measureLatency && !latencies.empty()) {
        std::cout << "Samples: " << latencies.size() << '\n';
        std::cout << "p50: "
                  << percentile(latencies, 0.50) << " ns\n";
        std::cout << "p99: "
                  << percentile(latencies, 0.99) << " ns\n";
        std::cout << "p99.9: "
                  << percentile(latencies, 0.999) << " ns\n";
    }

    std::cout << "================================\n";

    return rejected == 0 &&
           active.size() == engine.openOrderCount() ? 0 : 2;
}
