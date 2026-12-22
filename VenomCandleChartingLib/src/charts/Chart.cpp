#include "charts/Chart.h"
#include "data/TpoProfile.h"
#include "utils/Log.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <chrono>
#include <limits>
#include <cmath>
#include <limits>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <utility>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace vc {
namespace {
std::string safeDepthFileKey(const Instrument& instrument)
{
    std::string key = instrument.cacheKey();
    for (char& ch : key) {
        const auto c = static_cast<unsigned char>(ch);
        if (!std::isalnum(c) && ch != '-' && ch != '_') ch = '_';
    }
    return key.empty() ? "unknown" : key;
}
}

struct Chart::MarketSwitchState {
    struct Retry {
        std::chrono::steady_clock::time_point due;
        std::uint64_t generation = 0;
        std::function<void()> action;
    };
    struct Job {
        std::uint64_t generation = 0;
        std::string symbol;
        Timeframe timeframe;
        bool response = false;
        std::optional<TimestampNs> afterTime;
        MarketHistory history;
        std::shared_ptr<const std::vector<Candle>> cachedCandles;
        std::shared_ptr<const std::vector<Tick>> cachedTicks;
        std::size_t footprintMaxLevels = 10;
        std::size_t footprintRowWidth = 1;
    };
    struct Ready {
        std::uint64_t generation = 0;
        CandleSeries series;
        FootprintMap footprints;
        std::vector<Tick> ticks;
    };
    struct Live { std::uint64_t generation = 0; Tick tick; };

    std::mutex mutex;
    std::condition_variable cv;
    std::deque<Job> jobs;
    std::deque<Ready> ready;
    std::deque<Live> live;
    std::deque<CandleSeries> retiredSeries;
    std::vector<Retry> retries;
    std::uint64_t generation = 0;
    bool historyReady = true;
    std::string error;
    std::size_t maxLive = 4'000'000;
    std::size_t droppedLive = 0;
    bool stop = false;
    std::thread worker;

    void pushJob(Job job)
    {
        {
            std::lock_guard lock(mutex);
            if (stop || job.generation != generation) return;
            jobs.push_back(std::move(job));
        }
        cv.notify_one();
    }

    void scheduleRetry(std::uint64_t retryGeneration, std::chrono::milliseconds delay,
                       std::function<void()> action)
    {
        {
            std::lock_guard lock(mutex);
            if (stop || retryGeneration != generation) return;
            retries.push_back({std::chrono::steady_clock::now() + delay,
                               retryGeneration, std::move(action)});
        }
        cv.notify_one();
    }
};

namespace {
template<class T, class Key>
std::vector<T> mergeSorted(const std::vector<T>& base, std::vector<T> incoming, Key key)
{
    if (base.empty()) return incoming;
    if (incoming.empty()) return base;
    std::vector<T> result;
    result.reserve(base.size() + incoming.size());
    std::size_t i = 0, j = 0;
    while (i < base.size() && j < incoming.size()) {
        const auto a = key(base[i]), b = key(incoming[j]);
        if (a < b) result.push_back(base[i++]);
        else if (b < a) result.push_back(std::move(incoming[j++]));
        else { result.push_back(std::move(incoming[j++])); ++i; }
    }
    result.insert(result.end(), base.begin() + static_cast<std::ptrdiff_t>(i), base.end());
    result.insert(result.end(), std::make_move_iterator(incoming.begin() + static_cast<std::ptrdiff_t>(j)),
                  std::make_move_iterator(incoming.end()));
    return result;
}

void compressEqualHeight(Chart::Footprint& levels, std::size_t maxLevels)
{
    if (levels.empty() || maxLevels == 0) return;
    const std::int64_t first = levels.front().firstPriceTick;
    const std::int64_t last = levels.back().lastPriceTick;
    const std::uint64_t span = static_cast<std::uint64_t>(last - first) + 1u;
    const std::uint64_t width = span / maxLevels + (span % maxLevels != 0u ? 1u : 0u);
    const std::size_t count = static_cast<std::size_t>(std::min<std::uint64_t>(
        maxLevels, span / width + (span % width != 0u ? 1u : 0u)));
    Chart::Footprint merged(count);
    for (std::size_t i = 0; i < count; ++i) {
        const auto low = first + static_cast<std::int64_t>(i * width);
        merged[i].firstPriceTick = low;
        merged[i].lastPriceTick = std::min(last, low + static_cast<std::int64_t>(width) - 1);
    }
    for (const auto& level : levels) {
        const std::int64_t center = level.firstPriceTick + (level.lastPriceTick - level.firstPriceTick) / 2;
        const auto offset = static_cast<std::uint64_t>(center - first);
        const std::size_t index = std::min<std::size_t>(count - 1, static_cast<std::size_t>(offset / width));
        merged[index].buy += level.buy;
        merged[index].sell += level.sell;
        if (level.largestBuyTradeQuantity > merged[index].largestBuyTradeQuantity) {
            merged[index].largestBuyTradeQuantity = level.largestBuyTradeQuantity;
            merged[index].largestBuyTradeTime = level.largestBuyTradeTime;
            merged[index].largestBuyTradePrice = level.largestBuyTradePrice;
        }
        if (level.largestSellTradeQuantity > merged[index].largestSellTradeQuantity) {
            merged[index].largestSellTradeQuantity = level.largestSellTradeQuantity;
            merged[index].largestSellTradeTime = level.largestSellTradeTime;
            merged[index].largestSellTradePrice = level.largestSellTradePrice;
        }
    }
    levels = std::move(merged);
}

void addFootprintTick(std::map<TimestampNs, Chart::Footprint>& footprints,
                      const Tick& tick, const Timeframe& timeframe,
                      std::size_t maxLevels, std::size_t rowWidth,
                      std::size_t maxCandles, double& previousPrice,
                      TradeSide& previousSide)
{
    if (!std::isfinite(tick.price) || tick.price <= 0.0 ||
        !std::isfinite(tick.quantity) || tick.quantity < 0.0) return;
    constexpr double tickSize = 0.01;
    const auto rawPrice = static_cast<std::int64_t>(std::llround(tick.price / tickSize));
    const auto width = static_cast<std::int64_t>(std::max<std::size_t>(rowWidth, 1));
    const auto price = (rawPrice >= 0 ? rawPrice / width : (rawPrice - width + 1) / width) * width;
    auto& levels = footprints[timeframe.bucketStart(tick.timestamp)];
    auto it = std::lower_bound(levels.begin(), levels.end(), price,
        [](const Chart::FootprintLevel& level, std::int64_t p) { return level.lastPriceTick < p; });
    if (it == levels.end() || price < it->firstPriceTick)
        it = levels.insert(it, Chart::FootprintLevel{price, price + width - 1});
    const TradeSide inferredSide = TickClassifier::classify(tick, previousPrice, previousSide);
    const TradeSide side = tick.side == TradeSide::Unknown ? inferredSide : tick.side;
    if (side == TradeSide::Buy) {
        it->buy += tick.quantity;
        if (tick.quantity > it->largestBuyTradeQuantity) {
            it->largestBuyTradeQuantity = tick.quantity;
            it->largestBuyTradeTime = tick.timestamp;
            it->largestBuyTradePrice = tick.price;
        }
    } else if (side == TradeSide::Sell) {
        it->sell += tick.quantity;
        if (tick.quantity > it->largestSellTradeQuantity) {
            it->largestSellTradeQuantity = tick.quantity;
            it->largestSellTradeTime = tick.timestamp;
            it->largestSellTradePrice = tick.price;
        }
    }
    else { it->buy += tick.quantity * 0.5; it->sell += tick.quantity * 0.5; }
    compressEqualHeight(levels, maxLevels);
    while (footprints.size() > maxCandles) footprints.erase(footprints.begin());
}
}

Chart::Chart(ChartConfig config, std::shared_ptr<MarketDataCache> marketCache)
    : m_config(std::move(config))
    , m_series(std::make_shared<CandleSeries>(m_config.timeframe, m_config.maxCandles))
    , m_builder(m_config.timeframe)
    , m_processor(m_config.maxQueuedTicks)
    , m_viewport(m_config.view)
    , m_marketSwitch(std::make_shared<MarketSwitchState>())
    , m_marketCache(marketCache ? std::move(marketCache) : std::make_shared<MarketDataCache>())
{
    m_activeInstrument.symbol = m_config.symbol;
    m_marketSwitch->maxLive = m_config.maxQueuedTicks;
    auto state = m_marketSwitch;
    std::shared_ptr<MarketDataCache> cache = m_marketCache;
    const std::size_t maxCandles = m_config.maxCandles;
    m_marketSwitch->worker = std::thread([state, cache = std::move(cache), maxCandles] {
        for (;;) {
            MarketSwitchState::Job job;
            std::function<void()> retryAction;
            bool retryReady = false;
            bool retiredReady = false;
            {
                std::unique_lock lock(state->mutex);
                for (;;) {
                    if (state->stop) state->retries.clear();
                    if (state->stop && state->jobs.empty() && state->retiredSeries.empty()) return;
                    if (!state->retiredSeries.empty()) {
                        CandleSeries retired = std::move(state->retiredSeries.front());
                        state->retiredSeries.pop_front();
                        retiredReady = true;
                        break; // release large prior-series storage off the render thread
                    }
                    if (!state->jobs.empty()) {
                        job = std::move(state->jobs.front());
                        state->jobs.pop_front();
                        if (job.generation != state->generation) continue;
                        break;
                    }
                    const auto nextRetry = std::min_element(state->retries.begin(), state->retries.end(),
                        [](const auto& a, const auto& b) { return a.due < b.due; });
                    if (nextRetry != state->retries.end()) {
                        const auto now = std::chrono::steady_clock::now();
                        if (nextRetry->due <= now) {
                            auto retry = std::move(*nextRetry);
                            state->retries.erase(nextRetry);
                            if (!state->stop && retry.generation == state->generation)
                                retryAction = std::move(retry.action);
                            retryReady = true;
                            break;
                        }
                        state->cv.wait_until(lock, nextRetry->due);
                    } else {
                        state->cv.wait(lock);
                    }
                }
            }
            if (retiredReady) continue;
            if (retryReady) {
                if (retryAction) {
                    try { retryAction(); } catch (...) {}
                }
                continue;
            }

            if (job.response && !job.history.success) {
                std::lock_guard lock(state->mutex);
                if (job.generation == state->generation) {
                    state->historyReady = true;
                    state->error = "History request failed";
                }
                continue; // leave cached/previous display intact after provider failure
            }

            auto cachedCandles = job.cachedCandles;
            auto cachedTicks = job.cachedTicks;
            std::vector<Candle> candles;
            std::vector<Tick> ticks;
            if (job.response) {
                const bool hadHistoryCandles = !job.history.candles.empty();
                auto newTicks = std::move(job.history.ticks);
                if (!std::is_sorted(job.history.candles.begin(), job.history.candles.end(),
                        [](const Candle& a, const Candle& b) { return a.openTime < b.openTime; }))
                    std::stable_sort(job.history.candles.begin(), job.history.candles.end(),
                        [](const Candle& a, const Candle& b) { return a.openTime < b.openTime; });
                if (!std::is_sorted(newTicks.begin(), newTicks.end(), [](const Tick& a, const Tick& b) {
                        if (a.timestamp != b.timestamp) return a.timestamp < b.timestamp;
                        return a.sequence < b.sequence;
                    }))
                    std::stable_sort(newTicks.begin(), newTicks.end(), [](const Tick& a, const Tick& b) {
                        if (a.timestamp != b.timestamp) return a.timestamp < b.timestamp;
                        return a.sequence < b.sequence;
                    });
                if (job.afterTime) {
                    if (!cachedCandles) cachedCandles = cache->candles(job.symbol, job.timeframe);
                    if (!cachedTicks) cachedTicks = cache->ticks(job.symbol);
                    if (cachedCandles) candles = *cachedCandles;
                    candles = mergeSorted(candles, std::move(job.history.candles),
                        [](const Candle& c) { return c.openTime; });
                    if (cachedTicks) ticks = *cachedTicks;
                    ticks = mergeSorted(ticks, newTicks,
                        [](const Tick& t) { return std::pair{t.timestamp, t.sequence}; });
                } else {
                    candles = std::move(job.history.candles);
                    ticks = std::move(newTicks);
                    if (candles.empty() && cachedCandles) candles = *cachedCandles;
                    if (ticks.empty() && cachedTicks) ticks = *cachedTicks;
                }
                if (!ticks.empty()) cache->putTicks(job.symbol, ticks);
                if (!hadHistoryCandles && !newTicks.empty() && cachedCandles && !cachedCandles->empty()) {
                    CandleSeries built(job.timeframe, maxCandles);
                    built.replaceAll(*cachedCandles);
                    CandleBuilder builder(job.timeframe);
                    builder.primeFrom(built);
                    for (const Tick& tick : newTicks) builder.push(tick, built);
                    candles.assign(built.candles().begin(), built.candles().end());
                }
            } else {
                if (cachedCandles) candles = *cachedCandles;
                if (cachedTicks) ticks = *cachedTicks;
            }

            if (candles.empty() && !ticks.empty()) {
                std::stable_sort(ticks.begin(), ticks.end(), [](const Tick& a, const Tick& b) {
                    if (a.timestamp != b.timestamp) return a.timestamp < b.timestamp;
                    return a.sequence < b.sequence;
                });
                CandleSeries built(job.timeframe, maxCandles);
                CandleBuilder builder(job.timeframe);
                for (const Tick& tick : ticks) builder.push(tick, built);
                candles.assign(built.candles().begin(), built.candles().end());
            }
            // Retain the worker-owned vector for a zero-copy move into the
            // live chart; the cache makes its own immutable background copy.
            if (job.response || cachedCandles == nullptr) cache->putCandles(job.symbol, job.timeframe, candles);

            CandleSeries prepared(job.timeframe, maxCandles);
            prepared.replaceAllOwned(std::move(candles));
            std::map<TimestampNs, Chart::Footprint> footprints;
            const TimestampNs historyStart = prepared.empty() ? std::numeric_limits<TimestampNs>::min()
                                                               : prepared[0].openTime;
            const TimestampNs historyEnd = prepared.empty() ? std::numeric_limits<TimestampNs>::max()
                : prepared.back().openTime + job.timeframe.nanoseconds();
            double lastFootprintPrice = 0.0;
            TradeSide lastFootprintSide = TradeSide::Unknown;
            for (const Tick& tick : ticks) {
                if (tick.timestamp < historyStart || tick.timestamp >= historyEnd) continue;
                addFootprintTick(footprints, tick, job.timeframe, job.footprintMaxLevels,
                                 job.footprintRowWidth, maxCandles,
                                 lastFootprintPrice, lastFootprintSide);
            }
            {
                std::lock_guard lock(state->mutex);
                if (state->stop || job.generation != state->generation) continue;
                if (job.response) {
                    state->historyReady = true;
                    state->error.clear();
                }
                state->ready.clear();
                state->ready.push_back({job.generation, std::move(prepared), std::move(footprints),
                                        std::move(ticks)});
            }
        }
    });
}

Chart::~Chart()
{
    if (m_marketSource && m_marketGeneration) m_marketSource->unsubscribe(m_marketGeneration);
    {
        std::lock_guard lock(m_marketSwitch->mutex);
        m_marketSwitch->stop = true;
        ++m_marketSwitch->generation;
    }
    m_marketSwitch->cv.notify_all();
    if (m_marketSwitch->worker.joinable()) m_marketSwitch->worker.join();
}

void Chart::setMarketDataSource(MarketDataSource* source)
{
    if (m_marketSource == source) return;
    if (m_sharedDataFollower) {
        m_marketSource = source;
        return;
    }
    if (source && !m_activeInstrument.symbol.empty()) {
        setMarket(m_activeInstrument, *source); // setMarket cancels the old provider generation
        return;
    }
    if (m_marketSource && m_marketGeneration) m_marketSource->unsubscribe(m_marketGeneration);
    if (m_marketSource || m_marketGeneration != 0) {
        const std::uint64_t invalidated = ++m_marketGeneration;
        std::lock_guard lock(m_marketSwitch->mutex);
        m_marketSwitch->generation = invalidated;
        m_marketSwitch->historyReady = true;
        m_marketSwitch->error.clear();
        m_marketSwitch->jobs.clear();
        m_marketSwitch->ready.clear();
        m_marketSwitch->live.clear();
    }
    m_marketSource = source;
}

void Chart::setHistoricalInstrument(Instrument instrument)
{
    setMarketDataSource(nullptr);
    m_config.symbol = instrument.symbol;
    m_activeInstrument = std::move(instrument);
    m_processor.clear();
}

void Chart::setMarketDepthHistoryDirectory(std::filesystem::path directory)
{
    m_marketDepthHistoryDirectory = std::move(directory);
    if (m_marketDepthHistoryDirectory.empty()) return;
    Instrument instrument = m_activeInstrument;
    if (instrument.symbol.empty()) instrument.symbol = m_config.symbol;
    m_marketDepth.load(std::memory_order_acquire)->setHistoryFile(
        m_marketDepthHistoryDirectory / (safeDepthFileKey(instrument) + ".depthlog"));
}

void Chart::shareMarketDataWith(Chart& owner) noexcept
{
    if (this == &owner || m_config.symbol != owner.m_config.symbol || m_config.timeframe != owner.m_config.timeframe)
        return;
    m_series = owner.m_series;
    m_tpoStore = owner.m_tpoStore;
    m_timeAndSales = owner.m_timeAndSales;
    m_footprints = owner.m_footprints;
    m_footprintRevision = owner.m_footprintRevision;
    shareMarketDepthWith(owner);
    m_sharedDataFollower = true;
}

bool Chart::setMarket(std::string symbol, MarketDataSource& source)
{
    Instrument instrument;
    instrument.symbol = std::move(symbol);
    return setMarket(instrument, source);
}

bool Chart::setMarket(const Instrument& instrument, MarketDataSource& source)
{
    if (instrument.symbol.empty()) return false;
    if (m_sharedDataFollower && instrument.symbol == m_config.symbol) {
        m_activeInstrument = instrument;
        m_marketSource = &source;
        notifyOptionChainDemandChanged();
        return true;
    }
    const bool symbolChanged = instrument.symbol != m_config.symbol;
    if (m_sharedDataFollower || m_series.use_count() > 1) {
        m_series = std::make_shared<CandleSeries>(m_config.timeframe, m_config.maxCandles);
        m_tpoStore = std::make_shared<TpoStoreSlot>();
        m_footprints = std::make_shared<FootprintMap>();
        m_footprintRevision = std::make_shared<std::uint64_t>(0);
        m_marketDepth.store(std::make_shared<MarketDepthBook>(), std::memory_order_release);
        m_sharedDataFollower = false;
    } else if (symbolChanged) {
        m_marketDepth.store(std::make_shared<MarketDepthBook>(), std::memory_order_release);
    }
    const std::string symbol = instrument.cacheKey();
    const std::uint64_t oldGeneration = m_marketGeneration;
    MarketDataSource* oldSource = m_marketSource;
    const std::uint64_t generation = nextMarketDataGeneration();
    m_marketGeneration = generation;
    m_activeInstrument = instrument;
    m_config.symbol = instrument.symbol;
    if (!m_marketDepthHistoryDirectory.empty()) {
        m_marketDepth.load(std::memory_order_acquire)->setHistoryFile(
            m_marketDepthHistoryDirectory / (safeDepthFileKey(instrument) + ".depthlog"));
    }
    notifyOptionChainDemandChanged();
    if (symbolChanged) {
        m_timeAndSales = std::make_shared<TimeAndSalesBuffer>();
        m_timeAndSalesClassifier.reset();
    }
    // A manual scale tuned for the previous symbol can put every candle for
    // the new market outside the viewport. Keep the horizontal zoom, but
    // return the price axis to autoscale for the new instrument.
    m_viewport.resetPriceScale();
    m_marketSource = &source;
    // An attached tick engine is instrument-specific; keep a previous
    // instrument's persistent indexes from receiving the newly selected feed.
    m_marketDataEngine = nullptr;
    m_activeAggregation.reset();
    m_lastAggregationRevision = 0;
    m_processor.clear();
    {
        std::lock_guard lock(m_marketSwitch->mutex);
        m_marketSwitch->generation = generation;
        m_marketSwitch->historyReady = false;
        m_marketSwitch->error.clear();
        m_marketSwitch->live.clear();
        m_marketSwitch->jobs.clear();
        m_marketSwitch->ready.clear();
    }
    if (oldSource && oldGeneration) oldSource->unsubscribe(oldGeneration);

    auto cachedCandles = m_marketCache->candles(symbol, m_config.timeframe);
    auto cachedTicks = m_marketCache->ticks(symbol);
    std::optional<TimestampNs> after;
    if (cachedCandles && !cachedCandles->empty()) after = cachedCandles->back().openTime;
    else if (cachedTicks && !cachedTicks->empty()) after = cachedTicks->back().timestamp;

    if (cachedCandles || cachedTicks) {
        MarketSwitchState::Job cached;
        cached.generation = generation;
        cached.symbol = symbol;
        cached.timeframe = m_config.timeframe;
        cached.cachedCandles = cachedCandles;
        cached.cachedTicks = cachedTicks;
        cached.footprintMaxLevels = m_footprintMaxLevels;
        cached.footprintRowWidth = std::max(m_footprintMinTicks, m_footprintMaxTicks);
        m_marketSwitch->pushJob(std::move(cached));
    }

    std::weak_ptr<MarketSwitchState> weak = m_marketSwitch;
    try {
        source.subscribeLive(instrument, generation, [weak](std::uint64_t callbackGeneration, Tick tick) {
            if (auto state = weak.lock()) {
                std::lock_guard lock(state->mutex);
                if (state->stop || state->generation != callbackGeneration) return;
                if (state->live.size() >= state->maxLive && !state->live.empty()) {
                    state->live.pop_front();
                    ++state->droppedLive;
                }
                state->live.push_back({callbackGeneration, tick});
            }
        });
    } catch (...) {
        source.unsubscribe(generation);
        m_marketSource = nullptr;
        std::lock_guard lock(m_marketSwitch->mutex);
        m_marketSwitch->historyReady = true;
        m_marketSwitch->error = "Market data provider rejected the request";
        return false;
    }

    MarketHistoryRequest request{instrument.symbol, instrument, m_config.timeframe, generation, after};
    const auto footprintMaxLevels = m_footprintMaxLevels;
    const auto footprintRowWidth = std::max(m_footprintMinTicks, m_footprintMaxTicks);
    const auto enqueueResponse = [weak, symbol, timeframe = m_config.timeframe, after,
                                  footprintMaxLevels, footprintRowWidth]
        (std::uint64_t callbackGeneration, MarketHistory history) {
            if (auto state = weak.lock()) {
                MarketSwitchState::Job job;
                job.generation = callbackGeneration;
                job.symbol = symbol;
                job.timeframe = timeframe;
                job.response = true;
                job.afterTime = after;
                job.footprintMaxLevels = footprintMaxLevels;
                job.footprintRowWidth = footprintRowWidth;
                job.history = std::move(history);
                state->pushJob(std::move(job));
            }
        };
    auto retryDispatcher = std::make_shared<std::function<void(unsigned)>>();
    const std::weak_ptr<std::function<void(unsigned)>> weakRetryDispatcher = retryDispatcher;
    *retryDispatcher = [weak, sourcePtr = &source, request, enqueueResponse, weakRetryDispatcher](unsigned attempt) mutable {
        auto scheduleRetry = [weak, weakRetryDispatcher, request, enqueueResponse, attempt]() mutable {
            if (attempt >= 3) {
                MarketHistory failure;
                failure.success = false;
                enqueueResponse(request.generation, std::move(failure));
                return;
            }
            if (auto state = weak.lock()) {
                if (auto dispatcher = weakRetryDispatcher.lock()) {
                    state->scheduleRetry(request.generation, std::chrono::milliseconds(500 * (1u << attempt)), [dispatcher, nextAttempt = attempt + 1] {
                        (*dispatcher)(nextAttempt);
                    });
                }
            }
        };
        try {
            const auto keepAlive = weakRetryDispatcher.lock();
            sourcePtr->requestHistory(request,
                [keepAlive, enqueueResponse, scheduleRetry]
                (std::uint64_t callbackGeneration, MarketHistory history) mutable {
                    (void)keepAlive;
                    if (!history.success && history.retryable) {
                        scheduleRetry();
                        return;
                    }
                    enqueueResponse(callbackGeneration, std::move(history));
                });
        } catch (...) {
            scheduleRetry();
        }
    };
    (*retryDispatcher)(0);
    return true;
}

bool Chart::marketLoading() const
{
    std::lock_guard lock(m_marketSwitch->mutex);
    return !m_marketSwitch->historyReady;
}

std::string Chart::marketError() const
{
    std::lock_guard lock(m_marketSwitch->mutex);
    return m_marketSwitch->error;
}

void Chart::submitTick(const Tick& tick)
{
    if (m_sharedDataFollower) return;
    if (auto store = m_tpoStore->load(std::memory_order_acquire)) store->addTick(tick);
    Tick classified = tick;
    const TradeSide inferredSide = m_timeAndSalesClassifier.classify(tick);
    if (classified.side == TradeSide::Unknown) classified.side = inferredSide;
    if (m_hasTickIndicators.load(std::memory_order_acquire)) {
        std::lock_guard lock(m_indicatorTickMutex);
        m_pendingIndicatorTicks.push_back(classified);
    }
    m_historicalTickHistory.push_back(classified);
    m_timeAndSales->push(classified);
    if (m_marketDataEngine) m_marketDataEngine->ingest(classified);
    addFootprintTick(*m_footprints, classified, m_config.timeframe, m_footprintMaxLevels,
                     std::max(m_footprintMinTicks, m_footprintMaxTicks), m_config.maxCandles,
                     m_lastFootprintPrice, m_lastFootprintSide);
    ++*m_footprintRevision;
    m_processor.submit(classified);
}

void Chart::recordHistoricalFootprintTick(const Tick& tick)
{
    if (m_sharedDataFollower) return;
    addFootprintTick(*m_footprints, tick, m_config.timeframe, m_footprintMaxLevels,
                     std::max(m_footprintMinTicks, m_footprintMaxTicks), m_config.maxCandles,
                     m_lastFootprintPrice, m_lastFootprintSide);
    ++*m_footprintRevision;
}

void Chart::submitTicks(std::span<const Tick> ticks)
{
    for (const Tick& tick : ticks) submitTick(tick);
}

const Chart::Footprint* Chart::footprint(TimestampNs candleTime) const noexcept
{
    const auto it = m_footprints->find(candleTime);
    return it == m_footprints->end() ? nullptr : &it->second;
}

void Chart::requestHistoricalFootprints(std::size_t firstCandle, std::size_t lastCandle)
{
    if (m_footprintJob.valid()) {
        if (m_footprintJob.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        auto [generation, batch] = m_footprintJob.get();
        if (generation == m_footprintGeneration) {
            bool changed = false;
            for (auto& [time, rows] : batch)
                changed |= m_footprints->try_emplace(time, std::move(rows)).second;
            if (changed) ++*m_footprintRevision;
        }
    }
    if (!m_marketDataEngine || m_series->empty()) return;
    firstCandle = std::min(firstCandle, m_series->size() - 1);
    lastCandle = std::min(lastCandle, m_series->size() - 1);
    if (lastCandle < firstCandle) return;

    std::vector<TimestampNs> times;
    times.reserve(128);
    for (std::size_t i = firstCandle; i <= lastCandle && times.size() < 128; ++i) {
        const TimestampNs time = (*m_series)[i].openTime;
        if (m_footprints->find(time) == m_footprints->end()) times.push_back(time);
    }
    if (times.empty()) return;

    MarketDataEngine* engine = m_marketDataEngine;
    const TimestampNs interval = m_config.timeframe.nanoseconds();
    const double tickSize = engine->tickSize();
    const std::size_t maxLevels = m_footprintMaxLevels;
    const std::size_t rowWidth = std::max(m_footprintMinTicks, m_footprintMaxTicks);
    const std::uint64_t generation = m_footprintGeneration;
    m_footprintJob = std::async(std::launch::async,
        [engine, times = std::move(times), interval, tickSize, maxLevels, rowWidth, generation]() mutable {
            FootprintBatch output;
            output.reserve(times.size());
            for (TimestampNs time : times) {
                PriceLevelAggregate aggregate(tickSize);
                engine->queryPriceLevels(time, time + interval, aggregate);
                Footprint rows;
                const std::int64_t width = static_cast<std::int64_t>(rowWidth);
                for (const PriceLevelVolume& level : aggregate.levels()) {
                    const auto rawTick = static_cast<std::int64_t>(std::llround(
                        static_cast<double>(level.priceTicks) * tickSize / 0.01));
                    const auto low = (rawTick >= 0 ? rawTick / width : (rawTick - width + 1) / width) * width;
                    auto it = std::lower_bound(rows.begin(), rows.end(), low,
                        [](const FootprintLevel& row, std::int64_t price) { return row.lastPriceTick < price; });
                    if (it == rows.end() || low < it->firstPriceTick)
                        it = rows.insert(it, FootprintLevel{low, low + width - 1});
                    const double unknownHalf = level.unknownVolume * 0.5;
                    it->buy += level.buyVolume + unknownHalf;
                    it->sell += level.sellVolume + unknownHalf;
                    if (level.largestBuyTradeQuantity > it->largestBuyTradeQuantity) {
                        it->largestBuyTradeQuantity = level.largestBuyTradeQuantity;
                        it->largestBuyTradeTime = level.largestBuyTradeTime;
                        it->largestBuyTradePrice = level.largestBuyTradePrice;
                    }
                    if (level.largestSellTradeQuantity > it->largestSellTradeQuantity) {
                        it->largestSellTradeQuantity = level.largestSellTradeQuantity;
                        it->largestSellTradeTime = level.largestSellTradeTime;
                        it->largestSellTradePrice = level.largestSellTradePrice;
                    }
                }
                compressEqualHeight(rows, maxLevels);
                output.emplace_back(time, std::move(rows));
            }
            return std::make_pair(generation, std::move(output));
        });
}

void Chart::loadHistoricalCandles(std::span<const Candle> candles)
{
    if (m_sharedDataFollower) return;
    if (m_config.timeframe == Timeframe::minutes(1))
        if (auto store = m_tpoStore->load(std::memory_order_acquire)) store->mergeHistory(candles);
    m_processor.clear();
    m_footprints->clear();
    ++*m_footprintRevision;
    ++m_footprintGeneration;
    m_lastFootprintPrice = 0.0;
    m_lastFootprintSide = TradeSide::Unknown;
    m_timeAndSalesClassifier.reset();
    m_series->replaceAll(candles);
    m_builder.primeFrom(*m_series);
    m_viewport.resetView(m_series->size());
}

void Chart::loadHistoricalTicks(std::span<const Tick> ticks)
{
    if (m_sharedDataFollower) return;
    if (auto store = m_tpoStore->load(std::memory_order_acquire); store && !m_marketSource) {
        auto replacement = std::make_shared<TpoMinuteStore>();
        if (m_config.timeframe == Timeframe::minutes(1)) replacement->mergeHistory(m_series->candles());
        for (const auto& tick : ticks) replacement->addTick(tick);
        m_tpoStore->store(std::move(replacement), std::memory_order_release);
    }
    m_timeAndSales = std::make_shared<TimeAndSalesBuffer>(std::max<std::size_t>(ticks.size(), 4096));
    for (const Tick& tick : ticks) {
        m_timeAndSales->push(tick);
        recordHistoricalFootprintTick(tick);
    }
    m_timeAndSalesClassifier.reset();
    m_historicalTickHistory.assign(ticks.begin(), ticks.end());
}

void Chart::setTpoEnabled(bool enabled)
{
    if (m_sharedDataFollower) return;
    if (!enabled) {
        m_tpoStore->store({}, std::memory_order_release);
        return;
    }
    if (m_tpoStore->load(std::memory_order_acquire) && m_tpoGeneration == m_marketGeneration &&
        m_tpoSymbol == m_config.symbol && m_tpoTimeframe == m_config.timeframe && m_tpoSource == m_marketSource)
        return;
    m_tpoGeneration = m_marketGeneration;
    m_tpoSymbol = m_config.symbol;
    m_tpoTimeframe = m_config.timeframe;
    m_tpoSource = m_marketSource;
    const bool firstEnable = !m_tpoStore->load(std::memory_order_acquire);
    if (firstEnable && !m_viewport.plotRect().empty() && m_viewport.pixelsPerCandle() < 120.0)
        m_viewport.zoomTimeAt(m_viewport.plotRect().right(), 120.0 / m_viewport.pixelsPerCandle());
    auto store = std::make_shared<TpoMinuteStore>();
    m_tpoStore->store(store, std::memory_order_release);
    if (m_config.timeframe == Timeframe::minutes(1) && (!m_marketSource || m_displayedMarketGeneration == m_marketGeneration))
        store->mergeHistory(m_series->candles());
    if (!m_marketSource) {
        for (const auto& tick : m_historicalTickHistory) store->addTick(tick);
        return;
    }
    Instrument instrument = m_activeInstrument;
    if (instrument.symbol.empty()) instrument.symbol = m_config.symbol;
    // Higher timeframes can request their bracket bars directly, providing
    // deeper history and avoiding hundreds of thousands of minute bars.
    const auto bracket = Timeframe::seconds(tpoBracketSeconds(m_config.timeframe));
    MarketHistoryRequest request{instrument.symbol, instrument, bracket, nextMarketDataGeneration(), {}};
    request.syntheticParentTimeframe = m_config.timeframe;
    std::weak_ptr<TpoMinuteStore> weak = store;
    try {
        m_marketSource->requestHistory(request, [weak](std::uint64_t, MarketHistory history) {
            if (history.success)
                if (auto target = weak.lock()) target->mergeHistory(history.candles);
        });
    } catch (...) {
        // The chart remains usable and reports unavailable minute data.
    }
}

bool Chart::processPendingData()
{
    if (m_sharedDataFollower) return false;
    bool marketChanged = applyMarketUpdates();
    if (m_activeAggregation) {
        m_processor.clear();
        return syncAggregationCandles() || marketChanged;
    }
    if (m_sharedDataFollower) return applyMarketUpdates();
    const std::uint64_t before = m_series->revision();
    const std::size_t evicted = m_processor.drain(m_builder, *m_series);

    if (m_series->revision() == before) {
        return marketChanged;
    }

    if (evicted > 0) {
        m_viewport.onEviction(evicted, m_series->size());
    } else {
        m_viewport.onDataChanged(m_series->size());
    }
    return true;
}

bool Chart::applyMarketUpdates()
{
    std::deque<MarketSwitchState::Ready> ready;
    std::deque<MarketSwitchState::Live> live;
    {
        std::lock_guard lock(m_marketSwitch->mutex);
        ready.swap(m_marketSwitch->ready);
        if (m_marketSwitch->historyReady) live.swap(m_marketSwitch->live);
    }
    bool changed = false;
    for (auto& item : ready) {
        if (item.generation != m_marketGeneration) continue;
        m_processor.clear();
        *m_footprints = std::move(item.footprints);
        ++*m_footprintRevision;
        ++m_footprintGeneration;
        m_lastFootprintPrice = 0.0;
        m_lastFootprintSide = TradeSide::Unknown;
        m_timeAndSalesClassifier.reset();
        m_historicalTickHistory = item.ticks;
        {
            std::lock_guard tickLock(m_indicatorTickMutex);
            m_pendingIndicatorTicks.clear();
        }
        if (m_hasTickIndicators.load(std::memory_order_acquire) && !item.ticks.empty()) {
            std::lock_guard tickLock(m_indicatorTickMutex);
            m_pendingIndicatorTicks.reserve(m_pendingIndicatorTicks.size() + item.ticks.size());
            for (const Tick& tick : item.ticks) {
                Tick classified = tick;
                if (classified.side == TradeSide::Unknown)
                    classified.side = m_timeAndSalesClassifier.classify(tick);
                m_pendingIndicatorTicks.push_back(classified);
            }
            m_historicalTickHistory = m_pendingIndicatorTicks;
        }
        const std::uint64_t oldRevision = m_series->revision();
        CandleSeries retired = std::move(*m_series);
        *m_series = std::move(item.series);
        m_series->advanceRevisionAfter(oldRevision);
        m_displayedMarketGeneration = item.generation;
        m_builder = CandleBuilder(m_config.timeframe);
        m_builder.primeFrom(*m_series);
        m_viewport.onDataChanged(m_series->size());
        for (auto& overlay : m_overlays) overlay->invalidate();
        for (auto& pane : m_panes)
            for (const auto& indicator : pane.indicators()) indicator->invalidate();
        {
            std::lock_guard lock(m_marketSwitch->mutex);
            m_marketSwitch->retiredSeries.push_back(std::move(retired));
        }
        m_marketSwitch->cv.notify_one();
        changed = true;
    }
    for (const auto& item : live) {
        if (item.generation == m_marketGeneration && m_displayedMarketGeneration == m_marketGeneration) {
            if (auto store = m_tpoStore->load(std::memory_order_acquire)) store->addTick(item.tick);
            Tick classified = item.tick;
            const TradeSide inferredSide = m_timeAndSalesClassifier.classify(item.tick);
            if (classified.side == TradeSide::Unknown) classified.side = inferredSide;
            if (m_hasTickIndicators.load(std::memory_order_acquire)) {
                std::lock_guard tickLock(m_indicatorTickMutex);
                m_pendingIndicatorTicks.push_back(classified);
            }
            m_historicalTickHistory.push_back(classified);
            m_timeAndSales->push(classified);
            addFootprintTick(*m_footprints, classified, m_config.timeframe, m_footprintMaxLevels,
                             std::max(m_footprintMinTicks, m_footprintMaxTicks), m_config.maxCandles,
                             m_lastFootprintPrice, m_lastFootprintSide);
            ++*m_footprintRevision;
            m_processor.submit(classified);
        }
    }
    return changed;
}

void Chart::setPlotRect(const Rect& plotRect)
{
    m_viewport.setPlotRect(plotRect);
}

void Chart::updateScale()
{
    if (!m_viewport.autoScale() || m_series->empty() || m_viewport.plotRect().empty()) {
        return;
    }

    const auto [firstBase, lastBase] = m_viewport.visibleBaseRange(m_series->size());
    const std::size_t level = m_series->lodLevelForPixelsPerCandle(m_viewport.pixelsPerCandle(),
                                                                  m_config.view.lodMinPixelsPerCandle);
    const std::vector<Candle>& candles = m_series->lodCandles(level);
    if (candles.empty()) {
        return;
    }

    const std::size_t group = CandleSeries::lodGroupSize(level);
    std::size_t first = firstBase / group;
    std::size_t last = lastBase / group;
    if (first >= candles.size()) {
        first = candles.size() - 1;
    }
    last = std::min(last, candles.size() - 1);
    if (last < first) {
        last = first;
    }

    double low = std::numeric_limits<double>::max();
    double high = std::numeric_limits<double>::lowest();
    for (std::size_t i = first; i <= last; ++i) {
        low = std::min(low, candles[i].low);
        high = std::max(high, candles[i].high);
    }

    // Overlay lines and bands share the price axis with candles. Include
    // their visible samples in auto-scale so a valid indicator value outside
    // the candle range is not clipped away (for example a VWAP far below the
    // recent session's prices).
    const auto includeOverlayValue = [&](std::size_t index, double value) {
        if (index < firstBase || index > lastBase || !std::isfinite(value)) return;
        low = std::min(low, value);
        high = std::max(high, value);
    };
    for (const auto& overlay : m_overlays) {
        if (!overlay->visible) continue;
        for (const IndicatorLine& line : overlay->lines())
            for (const IndicatorPoint& point : line.points)
                includeOverlayValue(point.index, point.value);
        for (const IndicatorBand& band : overlay->bands()) {
            for (const IndicatorPoint& point : band.upper)
                includeOverlayValue(point.index, point.value);
            for (const IndicatorPoint& point : band.lower)
                includeOverlayValue(point.index, point.value);
        }
    }

    if (low <= high) {
        m_viewport.setAutoScaleRange(low, high);
    }
}

void Chart::resetView()
{
    m_viewport.resetView(m_series->size());
}

IndicatorPane& Chart::createPane(std::string_view name)
{
    return m_panes.emplace_back(name);
}

void Chart::removeOverlay(std::size_t index)
{
    if (index < m_overlays.size()) {
        m_overlays.erase(m_overlays.begin() + static_cast<std::ptrdiff_t>(index));
        notifyOptionChainDemandChanged();
    }
}

void Chart::notifyOptionChainDemandChanged()
{
    if (!m_optionChainDemand->callback) return;
    const bool overlayNeeded = std::any_of(m_overlays.begin(), m_overlays.end(),
        [](const auto& overlay) { return overlay->usesOptionChain(); });
    const Instrument* requestedUnderlying = m_optionChainDemand->toolUnderlyings.empty()
        ? nullptr : &m_optionChainDemand->toolUnderlyings.begin()->second;
    m_optionChainDemand->callback(overlayNeeded || requestedUnderlying != nullptr,
                               requestedUnderlying ? *requestedUnderlying : m_activeInstrument);
}

void Chart::removePaneIndicator(std::size_t paneIndex, std::size_t indicatorIndex)
{
    if (paneIndex >= m_panes.size()) {
        return;
    }
    IndicatorPane& pane = m_panes[paneIndex];
    pane.removeIndicator(indicatorIndex);
    if (pane.empty()) {
        m_panes.erase(m_panes.begin() + static_cast<std::ptrdiff_t>(paneIndex));
    }
}

void Chart::removePane(std::size_t paneIndex)
{
    if (paneIndex < m_panes.size()) {
        m_panes.erase(m_panes.begin() + static_cast<std::ptrdiff_t>(paneIndex));
    }
}

bool Chart::addRegisteredIndicator(std::string_view name)
{
    log::info("Chart adding registered indicator '%.*s' (before: overlays=%zu panes=%zu annotations=%zu)",
              static_cast<int>(name.size()), name.data(), m_overlays.size(), m_panes.size(), m_annotations.size());
    const IndicatorRegistration* registration = m_indicatorRegistry.find(name);
    if (!registration) {
        log::warn("Chart registry lookup failed for '%.*s'", static_cast<int>(name.size()), name.data());
        return false;
    }
    const std::size_t oldOverlayCount = m_overlays.size();
    const std::size_t oldAnnotationCount = m_annotations.size();
    std::vector<std::size_t> oldPaneIndicatorCounts;
    oldPaneIndicatorCounts.reserve(m_panes.size());
    for (const auto& pane : m_panes) oldPaneIndicatorCounts.push_back(pane.indicators().size());
    registration->addToChart(*this);
    log::info("Indicator factory '%.*s' ran (after: overlays=%zu panes=%zu annotations=%zu)",
              static_cast<int>(name.size()), name.data(), m_overlays.size(), m_panes.size(), m_annotations.size());
    for (std::size_t i = oldOverlayCount; i < m_overlays.size(); ++i) {
        m_overlays[i]->setTemplateName(std::string(name));
        m_overlays[i]->invalidate();
    }
    for (std::size_t i = oldAnnotationCount; i < m_annotations.size(); ++i)
        m_annotations[i]->setTemplateName(std::string(name));
    for (std::size_t paneIndex = 0; paneIndex < m_panes.size(); ++paneIndex) {
        const std::size_t firstNew = paneIndex < oldPaneIndicatorCounts.size()
            ? oldPaneIndicatorCounts[paneIndex] : 0;
        const auto indicators = m_panes[paneIndex].indicators();
        for (std::size_t i = firstNew; i < indicators.size(); ++i) {
            indicators[i]->setTemplateName(std::string(name));
            indicators[i]->invalidate();
        }
    }
    return true;
}

void Chart::setTimeframe(Timeframe tf)
{
    if (m_sharedDataFollower || m_series.use_count() > 1) {
        m_series = std::make_shared<CandleSeries>(m_config.timeframe, m_config.maxCandles);
        m_tpoStore = std::make_shared<TpoStoreSlot>();
        m_footprints = std::make_shared<FootprintMap>();
        m_footprintRevision = std::make_shared<std::uint64_t>(0);
        m_sharedDataFollower = false;
    }
    m_footprints->clear();
    ++*m_footprintRevision;
    ++m_footprintGeneration;
    const std::uint64_t oldRevision = m_series->revision();
    m_activeAggregation.reset();
    m_lastAggregationRevision = 0;
    m_config.timeframe = tf;
    *m_series = CandleSeries(tf, m_config.maxCandles);
    m_series->advanceRevisionAfter(oldRevision);
    m_builder = CandleBuilder(tf);
    m_processor.clear();
    m_viewport.resetView(0);
    // Invalidate all indicators so they recompute from scratch.
    for (auto& ov : m_overlays) ov->invalidate();
    if (m_marketSource && !m_activeInstrument.symbol.empty()) setMarket(m_activeInstrument, *m_marketSource);
}

bool Chart::setAggregationTimeframe(AggregationTimeframe timeframe)
{
    if (!m_marketDataEngine) return false;
    if (m_sharedDataFollower || m_series.use_count() > 1) {
        m_series = std::make_shared<CandleSeries>(m_config.timeframe, m_config.maxCandles);
        m_tpoStore = std::make_shared<TpoStoreSlot>();
        m_footprints = std::make_shared<FootprintMap>();
        m_footprintRevision = std::make_shared<std::uint64_t>(0);
        m_sharedDataFollower = false;
    }
    m_footprints->clear();
    ++*m_footprintRevision;
    ++m_footprintGeneration;
    m_marketDataEngine->registerTimeframe(timeframe, m_config.maxCandles);
    m_activeAggregation = std::move(timeframe);
    m_lastAggregationRevision = 0;
    std::int64_t seconds = m_activeAggregation->intervalSeconds();
    if (m_activeAggregation->period() == AggregationPeriod::Daily) seconds = 86'400;
    else if (m_activeAggregation->period() == AggregationPeriod::Weekly) seconds = 604'800;
    else if (m_activeAggregation->period() == AggregationPeriod::Monthly) seconds = 2'592'000;
    m_config.timeframe = Timeframe::fromSeconds(seconds);
    const std::uint64_t oldRevision = m_series->revision();
    *m_series = CandleSeries(m_config.timeframe, m_config.maxCandles);
    m_series->advanceRevisionAfter(oldRevision);
    m_builder = CandleBuilder(m_config.timeframe);
    m_processor.clear();
    m_viewport.resetView(0);
    for (auto& ov : m_overlays) ov->invalidate();
    syncAggregationCandles();
    return true;
}

bool Chart::syncAggregationCandles()
{
    if (!m_marketDataEngine || !m_activeAggregation) return false;
    bool changed = false;
    m_marketDataEngine->visitCandles(*m_activeAggregation,
        [&](std::span<const Candle> candles, std::uint64_t revision, std::size_t changedIndex) {
            if (revision == m_lastAggregationRevision) return;
            bool appended = false;
            if (changedIndex + 1 == candles.size() && m_series->size() == candles.size()) {
                m_series->updateLast(candles.back());
            } else if (changedIndex + 1 == candles.size() && m_series->size() + 1 == candles.size()
                       && (m_series->empty() || m_series->back().openTime == candles[candles.size() - 2].openTime)) {
                m_series->append(candles.back());
                appended = true;
            } else {
                m_series->replaceAll(candles);
                appended = true;
            }
            m_lastAggregationRevision = revision;
            if (appended) m_viewport.onDataChanged(m_series->size());
            changed = true;
        });
    return changed;
}

void Chart::updateIndicators()
{
    bool hasTickIndicators = false;
    for (const auto& indicator : m_overlays)
        hasTickIndicators |= indicator->usesTicks();
    for (const auto& pane : m_panes) {
        for (const auto& indicator : pane.indicators())
            hasTickIndicators |= indicator->usesTicks();
    }
    m_hasTickIndicators.store(hasTickIndicators, std::memory_order_release);

    const FootprintView footprints = footprintView();
    const OptionGreeksView greeks = optionGreeks();
    const MarketDepthView depth = marketDepth();
    TickView ticks;
    {
        std::lock_guard lock(m_indicatorTickMutex);
        if (!hasTickIndicators) {
            m_pendingIndicatorTicks.clear();
        } else if (!m_pendingIndicatorTicks.empty()) {
            m_pendingIndicatorTicks.swap(*m_indicatorTickBatch);
            m_pendingIndicatorTicks.clear();
            ticks = TickView(m_indicatorTickBatch);
        }
    }
    std::size_t first = 0;
    std::size_t last = 0;
    if (!m_series->empty()) {
        const double left = m_viewport.leftIndex();
        const double right = left + m_viewport.visibleCandles();
        first = static_cast<std::size_t>(std::max(0.0, std::floor(left)));
        last = static_cast<std::size_t>(std::max(0.0, std::ceil(right) - 1.0));
        first = std::min(first, m_series->size() - 1);
        last = std::min(std::max(last, first), m_series->size() - 1);
    }
    for (auto& overlay : m_overlays) {
        overlay->setActiveSymbol(m_config.symbol);
        OverlayIndicator* ptr = overlay.get();
        const bool needsOptionChain = overlay->usesOptionChain();
        const auto optionChain = m_optionChain;
        const std::string optionUnderlying = m_activeInstrument.cacheKey();
        m_indicatorEngine.submit([ptr, this, footprints, greeks, depth, ticks, first, last,
                                  needsOptionChain, optionChain, optionUnderlying] {
            ptr->update(*m_series, footprints, greeks, depth, ticks);
            ptr->updateVisibleRange(*m_series, footprints, depth, first, last);
            if (needsOptionChain && optionChain) {
                const auto now = std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::system_clock::now().time_since_epoch()).count();
                ptr->updateOptionChain(*m_series, *optionChain, optionUnderlying, now);
            }
        });
    }
    for (auto& pane : m_panes) {
        pane.scheduleUpdates(m_indicatorEngine, *m_series, footprints, greeks, ticks);
    }
}

void Chart::commitIndicators()
{
    m_indicatorEngine.flush();
    for (auto& overlay : m_overlays) {
        overlay->commitPending();
        overlay->commitVisibleRange();
    }
    for (auto& pane : m_panes) {
        pane.commitPending();
    }
}

} // namespace vc
