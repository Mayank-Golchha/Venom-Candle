#include <chrono>
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <thread>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#else
#include <sys/resource.h>
#endif

#include "data/MarketDataEngine.h"

namespace {
std::size_t processMemoryBytes()
{
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS counters{};
    counters.cb = sizeof(counters);
    return GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters))
        ? static_cast<std::size_t>(counters.WorkingSetSize) : 0;
#else
    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    return static_cast<std::size_t>(usage.ru_maxrss) * 1024;
#endif
}
}

int main(int argc, char** argv)
{
    using namespace std::chrono;
    const std::size_t count = argc > 1 ? static_cast<std::size_t>(std::stoull(argv[1])) : 1'000'000;
    const auto path = std::filesystem::temp_directory_path() / "venomcandle_market_data_bench.ticks";
    std::error_code ec;
    std::filesystem::remove(path, ec);
    constexpr vc::TimestampNs start = 1'735'703'100'000'000'000LL; // 2025-01-01, 09:15 IST
    vc::MarketDataEngine engine(path, 0.05, count + 1024, 256u * 1024u * 1024u);
    const auto ingestStart = steady_clock::now();
    for (std::size_t i = 0; i < count; ++i) {
        const auto tick = vc::Tick{start + static_cast<vc::TimestampNs>(i) * 1'000'000'000LL,
            100.0 + static_cast<double>(i % 20'000) * 0.05,
            static_cast<double>(i % 20 + 1), (i & 1) ? vc::TradeSide::Buy : vc::TradeSide::Sell,
            static_cast<std::uint64_t>(i + 1)};
        if (!engine.ingest(tick)) { std::fprintf(stderr, "ingestion queue overflow at %zu\n", i); return 2; }
    }
    const auto submitted = steady_clock::now();
    engine.flush();
    const auto flushed = steady_clock::now();
    std::vector<vc::Tick> diskRange;
    engine.tickStore().readRange(start, start + static_cast<vc::TimestampNs>(count) * 1'000'000'000LL, diskRange);
    const auto readDone = steady_clock::now();
    const auto visibleEnd = start + static_cast<vc::TimestampNs>(count) * 1'000'000'000LL;
    engine.requestVisibleRange(start, visibleEnd, 0, 0);
    for (int tries = 0; tries < 30000 && engine.cacheStats().blockReads < engine.tickStore().blockCount(); ++tries)
        std::this_thread::sleep_for(milliseconds(1));
    std::vector<vc::Tick> cached;
    const bool cacheReady = engine.tryReadCachedRange(start, visibleEnd, cached);
    const auto beforeWarmHit = engine.cacheStats();
    (void)engine.tryReadCachedRange(start, visibleEnd, cached);
    const auto afterWarmHit = engine.cacheStats();
    const auto cachedAt = steady_clock::now();
    const double submitSeconds = duration<double>(submitted - ingestStart).count();
    const double flushSeconds = duration<double>(flushed - submitted).count();
    const double readSeconds = duration<double>(readDone - flushed).count();
    const double prefetchSeconds = duration<double>(cachedAt - readDone).count();
    const auto fileBytes = std::filesystem::file_size(path);
    const auto warmHits = afterWarmHit.cacheHits - beforeWarmHit.cacheHits;
    const auto warmMisses = afterWarmHit.cacheMisses - beforeWarmHit.cacheMisses;
    const double cacheHitRate = warmHits + warmMisses ? static_cast<double>(warmHits) / (warmHits + warmMisses) : 1.0;
    std::printf("events=%zu submit_Mevents_s=%.3f flush_ms=%.2f disk_read_Mevents_s=%.3f compressed_bytes_per_tick=%.2f cache_ready=%s cache_blocks=%llu/%zu cached_ticks=%zu timeframe_1m_bars=%zu working_set_MiB=%.1f\n",
        count, static_cast<double>(count) / submitSeconds / 1e6, flushSeconds * 1000.0,
        readSeconds > 0 ? static_cast<double>(diskRange.size()) / readSeconds / 1e6 : 0.0,
        static_cast<double>(fileBytes) / std::max<std::size_t>(count, 1), cacheReady ? "true" : "false",
        static_cast<unsigned long long>(engine.cacheStats().blockReads), engine.tickStore().blockCount(),
        cached.size(), engine.candles(vc::AggregationTimeframe::intraday(60)).size(),
        static_cast<double>(processMemoryBytes()) / (1024.0 * 1024.0));
    std::printf("prefetch_ms=%.2f warm_cache_hit_rate=%.3f cache_hits=%llu cache_misses=%llu cache_bytes=%zu dropped=%zu missing_sequences=%llu duplicate_sequences=%llu\n",
        prefetchSeconds * 1000.0, cacheHitRate, static_cast<unsigned long long>(warmHits),
        static_cast<unsigned long long>(warmMisses),
        engine.cacheStats().cachedBytes, engine.droppedTicks(),
        static_cast<unsigned long long>(engine.storageDiagnostics().missingSequences),
        static_cast<unsigned long long>(engine.storageDiagnostics().duplicateSequences));
    std::filesystem::remove(path, ec);
    return cacheReady && diskRange.size() == count ? 0 : 1;
}
