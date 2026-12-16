#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <utility>

#include "data/Instrument.h"
#include "data/MarketDataSource.h"
#include "data/Timeframe.h"
#include "indicators/ml/MLIndicator.h"

namespace vc {

struct MLHistoryResult {
    Instrument instrument;
    Timeframe timeframe;
    MarketHistory history;
};

// Broker-neutral asynchronous history loader for ML indicators. It makes one
// logical request; broker adapters split that range into their largest
// supported per-request chunks and apply their own rate limits. This keeps
// provider-specific limits out of indicator code.
class MLHistoricalDataApi {
public:
    using Callback = std::function<void(MLHistoryResult)>;

    explicit MLHistoricalDataApi(MarketDataSource& source) noexcept : m_source(source) {}

    // Request from the supplied timestamp through the latest available bar.
    // Use fromTimeNs=0 to request the maximum history exposed by the broker.
    [[nodiscard]] std::uint64_t request(const Instrument& instrument,
                                        Timeframe timeframe,
                                        TimestampNs fromTimeNs,
                                        Callback callback)
    {
        const auto generation = nextMarketDataGeneration();
        if (!callback || instrument.symbol.empty() || !timeframe.valid()) {
            if (callback) callback({instrument, timeframe, MarketHistory{{}, {}, {}, false}});
            return generation;
        }

        MarketHistoryRequest request;
        request.symbol = instrument.symbol;
        request.instrument = instrument;
        request.timeframe = timeframe;
        request.generation = generation;
        // Setting this even when zero explicitly asks adapters to fetch the
        // full available range instead of their shorter default window.
        request.afterTime = std::max<TimestampNs>(0, fromTimeNs);
        m_source.requestHistory(request,
            [instrument, timeframe, callback = std::move(callback)](
                std::uint64_t, MarketHistory history) mutable {
                callback({instrument, timeframe, std::move(history)});
            });
        return generation;
    }

    [[nodiscard]] std::uint64_t requestMaxAvailable(const Instrument& instrument,
                                                    Timeframe timeframe,
                                                    Callback callback)
    {
        return request(instrument, timeframe, 0, std::move(callback));
    }

    [[nodiscard]] std::uint64_t requestFor(const Instrument& instrument,
                                           const MLIndicator& indicator,
                                           Callback callback)
    {
        const auto requirements = indicator.historyRequirements();
        return request(instrument, requirements.timeframe, requirements.fromTime,
                       std::move(callback));
    }

    // Convenience path that delivers directly to an ML indicator. The
    // indicator must remain alive until the asynchronous callback completes;
    // cancel the returned generation before destroying it if needed.
    [[nodiscard]] std::uint64_t requestIndicator(const Instrument& instrument,
                                                 MLIndicator& indicator)
    {
        const auto requirements = indicator.historyRequirements();
        return request(instrument, requirements.timeframe, requirements.fromTime,
            [&indicator, instrument, requirements](MLHistoryResult result) mutable {
                if (!result.history.success) {
                    indicator.onHistoricalDataError("Broker history request failed.");
                    return;
                }
                const bool enoughBars = requirements.minimumBars == 0 ||
                    result.history.candles.size() >= requirements.minimumBars;
                indicator.onHistoricalData({instrument, requirements.timeframe,
                    std::move(result.history.candles), enoughBars});
                if (!enoughBars)
                    indicator.onHistoricalDataError("Broker returned fewer candles than the indicator requires.");
            });
    }

    [[nodiscard]] std::uint64_t requestLookback(const Instrument& instrument,
                                                Timeframe timeframe,
                                                std::chrono::nanoseconds lookback,
                                                Callback callback)
    {
        const auto now = std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        const auto span = std::max<std::int64_t>(0, lookback.count());
        const auto from = span > now ? 0 : now - span;
        return request(instrument, timeframe, from, std::move(callback));
    }

    // History requests use the same generation token as live requests, so
    // adapters can stop queued/in-flight chunk work through their normal API.
    void cancel(std::uint64_t generation) noexcept { m_source.unsubscribe(generation); }

private:
    MarketDataSource& m_source;
};

} // namespace vc
