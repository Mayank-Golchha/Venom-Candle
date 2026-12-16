// // #include "venom/scanner/venom_scanner.h"

// // #include <cmath>
// // #include <cstdint>
// // #include <iostream>
// // #include <string>
// // #include <vector>

// // using namespace vc::scanner;

// // int main()
// // {
// //     constexpr int symbolCount = 50;
// //     constexpr int barCount = 100;
// //     constexpr TimestampNs dayNs = 86'400'000'000'000LL;
// //     constexpr TimestampNs start = 1'700'000'000'000'000'000LL;

// //     MarketDataStore market;
// //     market.reserve(symbolCount);
// //     std::vector<std::string> symbols;
// //     symbols.reserve(symbolCount);

// //     for (int i = 0; i < symbolCount; ++i) {
// //         InstrumentInfo info;
// //         info.symbol = "SIM" + std::to_string(i + 1);
// //         info.name = info.symbol;
// //         info.exchange = "SIM";
// //         const InstrumentId id = market.addInstrument(std::move(info));
// //         symbols.push_back(market.instrument(id).symbol);

// //         std::vector<Candle> candles;
// //         candles.reserve(barCount);
// //         double previous = 100.0 + i * 10.0;
// //         for (int bar = 0; bar < barCount; ++bar) {
// //             const double close = 100.0 + i * 10.0 + bar * 0.25 + std::sin(bar * 0.2) * 2.0;
// //             Candle candle;
// //             candle.openTime = start + static_cast<TimestampNs>(bar) * dayNs;
// //             candle.open = previous;
// //             candle.high = std::max(previous, close) + 1.0;
// //             candle.low = std::min(previous, close) - 1.0;
// //             candle.close = close;
// //             candle.volume = 1000.0 + bar * 20.0 + i * 100.0;
// //             candle.turnover = close * candle.volume;
// //             candles.push_back(candle);
// //             previous = close;
// //         }
// //         market.setSeries(id, Timeframe::Day1, std::move(candles));
// //     }

// //     ScannerConfig config;
// //     config.parallel = true;
// //     Scanner scanner(config);

// //     auto definition = ScannerDefinition::fromText(
// //         "filter close > 200 and volume > 0\n"
// //         "value close_price = close\n"
// //         "value daily_change = change_pct\n"
// //         "rank close\n"
// //         "limit 10\n",
// //         config, &scanner.indicators());

// //     if (!definition) {
// //         std::cerr << "Scanner definition error: " << definition.error() << '\n';
// //         return 1;
// //     }

// //     RunOptions options;
// //     options.parallel = true;
// //     auto result = scanner.run(definition.value(), symbols, market, nullptr, nullptr, options);
// //     if (!result) {
// //         std::cerr << "Scan error: " << result.error() << '\n';
// //         return 1;
// //     }

// //     std::cout << "Simulated symbols: " << symbolCount << '\n';
// //     std::cout << "Bars per symbol: " << barCount << '\n';
// //     std::cout << "Evaluated: " << result.value().stats.evaluated << '\n';
// //     std::cout << "Matched: " << result.value().stats.matched << '\n';
// //     std::cout << "Returned: " << result.value().stats.returned << "\n\n";

// //     for (const auto& row : result.value().rows) {
// //         std::cout << row.symbol << " | close=" << row.rankValue.number
// //                   << " | rank=" << row.rank << '\n';
// //     }
// //     return 0;
// // }




// #include "venom/scanner/venom_scanner.h"

// #include <cmath>
// #include <cstdint>
// #include <iostream>
// #include <string>
// #include <vector>

// using namespace vc::scanner;

// int main() {
//     constexpr TimestampNs day = 86'400'000'000'000LL;
//     constexpr int stockCount = 50;
//     constexpr int barCount = 100;
//     constexpr TimestampNs start = 1'700'000'000'000'000'000LL;

//     MarketDataStore market;
//     std::vector<InstrumentId> ids;
//     ids.reserve(stockCount);
//     market.reserve(stockCount);

//     for (int i = 0; i < stockCount; ++i) {
//         InstrumentInfo info;
//         info.symbol = "SIM" + std::to_string(i + 1);
//         info.name = info.symbol;
//         info.exchange = "SIM";
//         const InstrumentId id = market.addInstrument(std::move(info));
//         ids.push_back(id);

//         std::vector<Candle> candles;
//         candles.reserve(barCount);
//         double previousClose = 80.0 + i * 15.0;

//         for (int bar = 0; bar < barCount; ++bar) {
//             const double drift = 0.35 + (i % 7) * 0.08;
//             const double close = previousClose + drift + std::sin(bar * 0.35 + i) * 2.0;
//             Candle candle;
//             candle.openTime = start + static_cast<TimestampNs>(bar) * day;
//             candle.open = previousClose;
//             candle.close = close;
//             candle.high = std::max(candle.open, candle.close) + 1.0;
//             candle.low = std::min(candle.open, candle.close) - 1.0;
//             candle.volume = 100'000.0 + i * 10'000.0 + bar * 500.0;
//             candle.turnover = candle.close * candle.volume;
//             candles.push_back(candle);
//             previousClose = close;
//         }

//         market.setSeries(id, Timeframe::Day1, std::move(candles));
//         const auto series = market.series(id, Timeframe::Day1);
//         MarketSnapshot snapshot;
//         snapshot.timestamp = series.back().openTime + day / 2;
//         snapshot.last = series.back().close;
//         snapshot.close = series.back().close;
//         snapshot.prevClose = series[series.size() - 2].close;
//         snapshot.dayHigh = series.back().high;
//         snapshot.dayLow = series.back().low;
//         snapshot.volume = series.back().volume;
//         snapshot.turnover = series.back().turnover;
//         market.setSnapshot(id, snapshot);
//     }

//     Universe universe("SIMULATED", ids);
//     ScannerConfig config;
//     config.parallel = true;
//     Scanner scanner(config);

//     // Pure C++ conditions: no string expression or parser is used here.
//     auto definition = ScannerBuilder{}
//         .name("Simulated close-and-volume scan")
//         .filter(Cond::gt(MarketField::Close, 500.0))
//         .filter(Cond::gt(MarketField::Volume, 100'000.0))
//         .rank_by(MarketField::Close, false)
//         .limit(10)
//         .build();

//     auto result = scanner.run(definition, universe, market);
//     if (!result) {
//         std::cerr << "Scanner failed: " << result.error() << '\n';
//         return 1;
//     }

//     const auto& scan = result.value();
//     std::cout << "Simulated instruments: " << scan.stats.universeSize << '\n';
//     std::cout << "Evaluated: " << scan.stats.evaluated << '\n';
//     std::cout << "Matched: " << scan.stats.matched << '\n';
//     std::cout << "Returned: " << scan.stats.returned << "\n\n";

//     for (const auto& row : scan.rows) {
//         std::cout << row.rank << ". " << row.symbol
//                   << " | close=" << row.rankValue.number << '\n';
//     }

//     return 0;
// }





#include "venom/scanner/venom_scanner.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <random>
#include <string>
#include <thread>
#include <vector>

using namespace vc::scanner;

namespace {
constexpr TimestampNs kMinute = 60'000'000'000LL;
constexpr int kSymbols = 50;
constexpr int kHistoryBars = 30;
constexpr int kLookback = 20;
constexpr double kUnusualVolumeMultiple = 2.0;

struct SimInstrument {
    InstrumentId id{};
    std::string symbol;
    std::vector<Candle> candles;
    double price = 100.0;
};

void publish(MarketDataStore& market, SimInstrument& item) {
    market.setSeries(item.id, Timeframe::Minute1, item.candles);
    const Candle& current = item.candles.back();
    const Candle& previous = item.candles[item.candles.size() - 2];
    MarketSnapshot snapshot;
    snapshot.timestamp = current.openTime + kMinute;
    snapshot.last = current.close;
    snapshot.open = current.open;
    snapshot.close = current.close;
    snapshot.prevClose = previous.close;
    snapshot.dayHigh = current.high;
    snapshot.dayLow = current.low;
    snapshot.volume = current.volume;
    snapshot.turnover = current.close * current.volume;
    market.setSnapshot(item.id, snapshot);
}
}

int main() {
    std::mt19937_64 rng{std::random_device{}()};
    std::uniform_real_distribution<double> priceMove(-0.7, 0.7);
    std::uniform_real_distribution<double> normalVolume(8'000.0, 20'000.0);
    std::uniform_int_distribution<int> spikeChance(1, 10);

    MarketDataStore market;
    market.reserve(kSymbols);
    std::vector<SimInstrument> instruments;
    std::vector<InstrumentId> ids;
    instruments.reserve(kSymbols);
    ids.reserve(kSymbols);

    const TimestampNs now = 1'800'000'000'000'000'000LL;
    for (int i = 0; i < kSymbols; ++i) {
        SimInstrument item;
        item.symbol = "SIM" + std::to_string(i + 1);
        item.price = 80.0 + i * 12.0;

        InstrumentInfo info;
        info.symbol = item.symbol;
        info.name = item.symbol;
        info.exchange = "SIM";
        item.id = market.addInstrument(std::move(info));
        ids.push_back(item.id);

        item.candles.reserve(kHistoryBars);
        for (int b = 0; b < kHistoryBars; ++b) {
            Candle c;
            c.openTime = now - static_cast<TimestampNs>(kHistoryBars - b) * kMinute;
            c.open = item.price;
            item.price += priceMove(rng);
            c.close = item.price;
            c.high = std::max(c.open, c.close) + 0.2;
            c.low = std::min(c.open, c.close) - 0.2;
            c.volume = normalVolume(rng);
            c.turnover = c.close * c.volume;
            item.candles.push_back(c);
        }
        publish(market, item);
        instruments.push_back(std::move(item));
    }

    Universe universe("SIMULATED", ids);
    ScannerConfig config;
    config.parallel = true;
    Scanner scanner(config);

    // Current 1-minute volume >= 2x the mean of the previous 20 completed bars.
    auto definition = ScannerBuilder{}
        .name("Unusual live volume")
        .filter([](const ScanRow& row) {
            const auto bars = row.candles(Timeframe::Minute1);
            if (bars.size() < static_cast<std::size_t>(kLookback + 1)) return false;
            const double currentVolume = bars.back().volume;
            double sum = 0.0;
            for (int i = 1; i <= kLookback; ++i)
                sum += bars[bars.size() - 1 - i].volume;
            const double average = sum / kLookback;
            return average > 0.0 && currentVolume >= average * kUnusualVolumeMultiple;
        })
        .rank_by([](const ScanRow& row) {
            const auto bars = row.candles(Timeframe::Minute1);
            if (bars.size() < static_cast<std::size_t>(kLookback + 1)) return 0.0;
            double sum = 0.0;
            for (int i = 1; i <= kLookback; ++i)
                sum += bars[bars.size() - 1 - i].volume;
            const double average = sum / kLookback;
            return average > 0.0 ? bars.back().volume / average : 0.0;
        })
        .limit(20)
        .build();

    std::cout << "Live simulated unusual-volume scanner (Ctrl+C to stop)\n";
    std::cout << "Rule: latest 1-minute volume >= " << kUnusualVolumeMultiple
              << "x previous " << kLookback << "-bar average\n";

    std::uint64_t cycle = 0;
    while (true) {
        ++cycle;
        const TimestampNs barTime = now + static_cast<TimestampNs>(cycle) * kMinute;

        for (auto& item : instruments) {
            Candle c;
            c.openTime = barTime;
            c.open = item.price;
            item.price += priceMove(rng);
            c.close = item.price;
            c.high = std::max(c.open, c.close) + 0.2;
            c.low = std::min(c.open, c.close) - 0.2;
            c.volume = normalVolume(rng);
            if (spikeChance(rng) == 1) c.volume *= 4.0; // inject occasional volume spike
            c.turnover = c.close * c.volume;
            item.candles.push_back(c);
            if (item.candles.size() > kHistoryBars)
                item.candles.erase(item.candles.begin());
            publish(market, item);
        }

        auto result = scanner.run(definition, universe, market);
        if (!result) {
            std::cerr << "Scan error: " << result.error() << '\n';
        } else {
            const auto& scan = result.value();
            std::cout << "\nCycle " << cycle << " | matched " << scan.stats.matched
                      << " / " << scan.stats.universeSize << '\n';
            for (const auto& row : scan.rows) {
                std::cout << "  " << row.symbol << " | volume=" << row.rankValue.number
                          << "x average\n";
            }
            if (scan.rows.empty()) std::cout << "  No unusual volume currently.\n";
        }
        std::this_thread::sleep_for(std::chrono::seconds(2));
    }
}
