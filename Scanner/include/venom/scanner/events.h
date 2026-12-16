#pragma once

#include "venom/scanner/expression.h"
#include "venom/scanner/fundamentals.h"
#include "venom/scanner/market_data.h"
#include "venom/scanner/options.h"
#include "venom/scanner/scanner.h"
#include "venom/scanner/universe.h"

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace vc::scanner {

enum class EventMode : std::uint8_t {
    Edge = 0,   // emit on transition into / out of the condition
    Level = 1   // emit while the condition remains true (subject to cooldown)
};

enum class EventType : std::uint8_t {
    Enter = 0,
    Exit,
    Level,
    Update
};

struct EventRule {
    std::string name;
    CompiledExpression entry;
    CompiledExpression exit;
    EventMode mode = EventMode::Edge;
    std::uint64_t cooldownMs = 0;
    std::uint64_t reentryDelayMs = 0;
    bool duplicateSuppression = true;
    bool levelEvents = true;
};

struct ScannerEvent {
    InstrumentId id = kInvalidInstrument;
    std::string symbol;
    EventType type = EventType::Update;
    TimestampNs timestamp = kNoTimestamp;
    Value entryValue;
    Value exitValue;
    Value score;
    std::string rule;
    std::string error;
};

struct EventStats {
    std::size_t evaluated = 0;
    std::size_t entered = 0;
    std::size_t exited = 0;
    std::size_t levels = 0;
    std::size_t suppressed = 0;
    std::uint64_t elapsedNs = 0;
};

// Stateful event scanner. It runs the same compiled expressions as Scanner but
// keeps per-instrument state so it can emit edge transitions, apply cooldowns
// and re-entry delays, and persist its state across restarts.
class EventDrivenScanner {
public:
    EventDrivenScanner(ScannerConfig config, EventRule rule);
    ~EventDrivenScanner();

    EventDrivenScanner(const EventDrivenScanner&) = delete;
    EventDrivenScanner& operator=(const EventDrivenScanner&) = delete;

    [[nodiscard]] Result<std::vector<ScannerEvent>> update(
        const Universe& universe,
        const MarketDataStore& market,
        const FundamentalStore* fundamentals = nullptr,
        const OptionsData* options = nullptr,
        TimestampNs now = kNoTimestamp,
        std::span<const InstrumentId> changed = {});

    void reset();
    void reset(InstrumentId id);

    [[nodiscard]] const EventRule& rule() const noexcept;
    [[nodiscard]] const EventStats& stats() const noexcept;
    [[nodiscard]] bool isActive(InstrumentId id) const;
    [[nodiscard]] std::string saveStateJson() const;
    [[nodiscard]] Result<void> loadStateJson(std::string_view json);
    [[nodiscard]] Scanner& scanner() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace vc::scanner
