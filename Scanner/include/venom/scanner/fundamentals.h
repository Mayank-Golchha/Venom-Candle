#pragma once

#include "venom/scanner/result.h"
#include "venom/scanner/types.h"

#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace vc::scanner {

// A single fundamental observation. `availabilityTimestamp` is the moment the
// value became usable by the public. Historical scans must use this field, not
// the reporting-period end, to avoid look-ahead bias.
struct FundamentalValue {
    std::string metric;
    double value = kNaN;
    bool valid = false;

    TimestampNs periodEnd = kNoTimestamp;
    int fiscalYear = 0;
    TimestampNs sourceTimestamp = kNoTimestamp;
    TimestampNs publicationTimestamp = kNoTimestamp;
    TimestampNs availabilityTimestamp = kNoTimestamp;

    DataStatus status = DataStatus::Actual;
    std::string currency;
    std::string unit;
};

// Fundamental data supplied by the host. The store does not fetch anything and
// does not infer missing values. Any metric name is accepted so that custom
// provider metrics remain usable through fund("metric_name").
class FundamentalStore {
public:
    FundamentalStore() = default;

    void add(InstrumentId id, FundamentalValue value);
    void add(InstrumentId id, std::span<const FundamentalValue> values);

    [[nodiscard]] std::size_t size() const noexcept { return m_data.size(); }
    void resize(std::size_t count);

    // Latest observation usable at `asOf`. `asOf == 0` means live/latest.
    // Returns nullptr when no observation is available. A zero
    // availabilityTimestamp is only accepted for live queries.
    [[nodiscard]] const FundamentalValue* latest(InstrumentId id,
                                                  std::string_view metric,
                                                  TimestampNs asOf = kNoTimestamp) const;

    // All observations for a metric, sorted by availability timestamp.
    [[nodiscard]] std::span<const FundamentalValue> series(InstrumentId id,
                                                           std::string_view metric) const;

    // Previous annual observation relative to the latest usable record.
    [[nodiscard]] const FundamentalValue* previous(InstrumentId id,
                                                    std::string_view metric,
                                                    TimestampNs asOf,
                                                    int minDaysBack = 300) const;

    [[nodiscard]] bool hasMetric(InstrumentId id, std::string_view metric) const;
    [[nodiscard]] std::vector<std::string> metrics(InstrumentId id) const;

private:
    using MetricMap = std::unordered_map<std::string, std::vector<FundamentalValue>>;
    std::vector<MetricMap> m_data;
};

// Derived fundamental metrics. Formulas are documented in SCANNER_API.md.
// Ratios are returned as percentages where that is the market convention
// (ROE, margins, growth, yields); leverage ratios such as debt_to_equity are
// returned as plain ratios.
class FundamentalEngine {
public:
    [[nodiscard]] static Value value(const FundamentalStore& store,
                                     InstrumentId id,
                                     std::string_view metric,
                                     TimestampNs asOf = kNoTimestamp,
                                     double price = kNaN);

    [[nodiscard]] static bool isKnownMetric(std::string_view metric);
    [[nodiscard]] static std::vector<std::string_view> knownMetrics();
};

} // namespace vc::scanner
