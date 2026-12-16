#include "brokers/common/HistoryUtils.h"

#include <algorithm>
#include <utility>

namespace vc::brokers::common {

HistoryChunker::HistoryChunker(std::int64_t fromNs, std::int64_t toNs,
                               std::int64_t chunkNs) noexcept {
    m_cursor = fromNs;
    m_end = toNs;
    m_chunk = chunkNs > 0 ? chunkNs : 1;
    m_done = fromNs > toNs;
}

bool HistoryChunker::next(TimeRange& out) noexcept {
    if (m_done) return false;
    out.beginNs = m_cursor;
    out.endNs = std::min(m_cursor + m_chunk, m_end);
    if (out.endNs >= m_end) {
        m_done = true;
    } else {
        // Inclusive provider endpoints: advance past the last delivered
        // timestamp. Guard against overflow/zero progress.
        const std::int64_t nextCursor = out.endNs + 1;
        m_cursor = nextCursor > out.endNs ? nextCursor : out.endNs;
        if (m_cursor > m_end) m_done = true;
    }
    return true;
}

void sortAndDedupeCandles(std::vector<vc::Candle>& candles) {
    std::sort(candles.begin(), candles.end(),
        [](const vc::Candle& a, const vc::Candle& b) { return a.openTime < b.openTime; });
    std::size_t out = 0;
    for (const auto& candle : candles) {
        if (out > 0 && candles[out - 1].openTime == candle.openTime) candles[out - 1] = candle;
        else candles[out++] = candle;
    }
    candles.resize(out);
}

void rebucketCandles(std::vector<vc::Candle>& candles, std::int64_t bucketNs) {
    if (bucketNs <= 0) return;
    std::vector<vc::Candle> merged;
    merged.reserve(candles.size());
    for (const auto& candle : candles) {
        std::int64_t bucket = candle.openTime / bucketNs;
        if (candle.openTime % bucketNs != 0 && candle.openTime < 0) --bucket;
        bucket *= bucketNs;
        if (!merged.empty() && merged.back().openTime == bucket) {
            merged.back().merge(candle);
        } else {
            vc::Candle row = candle;
            row.openTime = bucket;
            merged.push_back(row);
        }
    }
    candles = std::move(merged);
}

void filterCandlesFrom(std::vector<vc::Candle>& candles, vc::TimestampNs fromNs) {
    candles.erase(std::remove_if(candles.begin(), candles.end(),
        [fromNs](const vc::Candle& candle) { return candle.openTime < fromNs; }), candles.end());
}

} // namespace vc::brokers::common
