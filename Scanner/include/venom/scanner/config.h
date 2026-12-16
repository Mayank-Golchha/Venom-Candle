#pragma once

#include "venom/scanner/result.h"
#include "venom/scanner/types.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace vc::scanner {

struct UniverseConfig {
    std::string name;
    std::vector<std::string> symbols;
    std::string base;
    std::vector<std::string> include;
    std::vector<std::string> exclude;
    std::string filter;
};

// Runtime configuration. Loading is optional; every field has a safe default.
// The scanner never reads a file unless the host explicitly calls loadFromFile.
struct ScannerConfig {
    std::size_t threadCount = 0;          // 0 => hardware concurrency
    std::size_t chunkSize = 256;          // parallel work granularity
    std::uint64_t maxExecutionMs = 0;     // 0 => no limit
    std::size_t maxResults = 0;           // 0 => no limit
    Timeframe primaryTimeframe = Timeframe::Day1;
    bool includeValues = true;
    bool parallel = true;
    std::size_t warmupBars = 0;
    std::string defaultUniverse;

    std::unordered_map<std::string, double> constants;
    std::vector<UniverseConfig> universes;

    [[nodiscard]] static Result<ScannerConfig> loadFromFile(const std::string& path);
    [[nodiscard]] static Result<ScannerConfig> fromJson(std::string_view json);
    [[nodiscard]] std::string toJson() const;

    [[nodiscard]] bool hasConstant(std::string_view name) const;
    [[nodiscard]] double constant(std::string_view name, double fallback = kNaN) const;
    [[nodiscard]] Result<void> validate() const;
};

} // namespace vc::scanner
