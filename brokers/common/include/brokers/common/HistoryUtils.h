// Reusable historical-data range planning and candle normalization.
#pragma once

#include <cstdint>
#include <vector>

#include "data/Candle.h"
#include "data/Tick.h"

namespace vc::brokers::common {

struct TimeRange {
    std::int64_t beginNs = 0;
    std::int64_t endNs = 0;
};

// Splits a possibly long history range into provider-safe chunks. The last
// chunk is clamped to the requested end. Empty/inverted ranges produce nothing.
class HistoryChunker {
public:
    HistoryChunker(std::int64_t fromNs, std::int64_t toNs, std::int64_t chunkNs) noexcept;
    [[nodiscard]] bool next(TimeRange& out) noexcept;

private:
    std::int64_t m_cursor = 0;
    std::int64_t m_end = 0;
    std::int64_t m_chunk = 0;
    bool m_done = true;
};

// Sorts ascending by open time, replacing duplicate buckets with the later row.
void sortAndDedupeCandles(std::vector<vc::Candle>& candles);

// Re-buckets already-sorted candles into `bucketNs` bars using Candle::merge.
void rebucketCandles(std::vector<vc::Candle>& candles, std::int64_t bucketNs);

// Drops candles older than `fromNs` (inclusive boundary is preserved).
void filterCandlesFrom(std::vector<vc::Candle>& candles, vc::TimestampNs fromNs);

} // namespace vc::brokers::common
