#include "indicators/ml/LorentzianClassification.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <utility>

#include "data/CandleSeries.h"
#include "data/MarketDataSource.h"
#include "indicators/ml/LorentzianCore.h"
#include "indicators/ml/MLHistoricalDataApi.h"

namespace vc {
namespace {

constexpr std::size_t kMinimumHistoryBars = 2000;

std::optional<std::int64_t> timeframeLookbackDays(Timeframe timeframe)
{
    switch (timeframe.secondsCount()) {
    case 60: return 30;
    case 300: return 90;
    case 900: return 180;
    case 3600: return 730;
    default: return std::nullopt;
    }
}

TimestampNs nowNs()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

bool validCandle(const Candle& candle)
{
    return std::isfinite(candle.open) && std::isfinite(candle.high) &&
        std::isfinite(candle.low) && std::isfinite(candle.close) &&
        candle.open > 0.0 && candle.high > 0.0 && candle.low > 0.0 && candle.close > 0.0;
}

Instrument instrumentFromCacheKey(std::string_view key)
{
    Instrument instrument;
    const auto first = key.find(':');
    if (first == std::string_view::npos) {
        instrument.symbol = std::string(key);
        return instrument;
    }
    const auto last = key.rfind(':');
    instrument.exchange = std::string(key.substr(0, first));
    if (last == first) instrument.symbol = std::string(key.substr(first + 1));
    else {
        instrument.symbol = std::string(key.substr(first + 1, last - first - 1));
        instrument.id = std::string(key.substr(last + 1));
    }
    instrument.name = instrument.symbol;
    return instrument;
}

} // namespace

struct LorentzianClassification::Impl {
    struct State {
        State(std::string stateKey, Instrument stateInstrument, Timeframe stateTimeframe,
              int initialNeighbors)
            : key(std::move(stateKey)), instrument(std::move(stateInstrument)), timeframe(stateTimeframe),
              neighborsCount(initialNeighbors), classifier([initialNeighbors] {
                  ml::lc::Settings settings;
                  settings.neighborsCount = initialNeighbors;
                  return settings;
              }()) {}
        std::string key;
        Instrument instrument;
        Timeframe timeframe;
        std::mutex mutex;
        bool requested = false;
        bool ready = false;
        bool historyFailed = false;
        unsigned historyAttempt = 0;
        std::uint64_t historyGeneration = 0;
        TimestampNs lastQueuedTime = 0;
        std::uint64_t revision = 0;
        std::size_t receivedBars = 0;
        int neighborsCount = 8;
        int appliedNeighborsCount = 8;
        int queuedNeighborsCount = 8;
        std::string status = "Loading history";
        std::vector<LorentzianSignal> signals;
        std::vector<LorentzianBarResult> results;
        // The classifier is only accessed on the background worker.
        ml::lc::Incremental classifier;

        static TimestampNs timeOf(const ml::lc::Bar& bar) {
            try { return std::stoll(bar.time); }
            catch (...) { return 0; }
        }

        void rebuild(int count) {
            const auto bars = classifier.bars();
            ml::lc::Settings settings;
            settings.neighborsCount = count;
            classifier.reset(bars, settings);
            std::vector<LorentzianSignal> nextSignals;
            std::vector<LorentzianBarResult> nextResults;
            const auto& calculated = classifier.results();
            const auto& calculatedBars = classifier.bars();
            nextResults.reserve(calculated.size());
            for (std::size_t i = 0; i < calculated.size(); ++i) {
                const TimestampNs time = timeOf(calculatedBars[i]);
                const auto& value = calculated[i];
                nextResults.push_back({time, value.prediction, value.signal,
                    value.kernel, value.startLong, value.startShort});
                if (value.startLong || value.startShort)
                    nextSignals.push_back({time,
                        value.startLong ? LorentzianSignalDirection::Long : LorentzianSignalDirection::Short,
                        value.prediction, value.kernel});
            }
            {
                std::lock_guard lock(mutex);
                neighborsCount = count;
                appliedNeighborsCount = count;
                receivedBars = calculatedBars.size();
                signals = std::move(nextSignals);
                results = std::move(nextResults);
                status = receivedBars < kMinimumHistoryBars
                    ? "Waiting for 2,000 candles (" + std::to_string(receivedBars) + ")" : "Ready";
                ++revision;
            }
        }
    };

    struct Worker {
        Worker() : thread([this] { run(); }) {}
        ~Worker() {
            {
                std::lock_guard lock(mutex);
                stopping = true;
            }
            cv.notify_all();
            if (thread.joinable()) thread.join();
        }
        void submit(std::function<void()> job) {
            {
                std::lock_guard lock(mutex);
                if (stopping) return;
                jobs.push_back(std::move(job));
            }
            cv.notify_one();
        }
        void run() {
            for (;;) {
                std::function<void()> job;
                {
                    std::unique_lock lock(mutex);
                    cv.wait(lock, [this] { return stopping || !jobs.empty(); });
                    if (stopping && jobs.empty()) return;
                    job = std::move(jobs.front());
                    jobs.pop_front();
                }
                if (job) job();
            }
        }
        std::mutex mutex;
        std::condition_variable cv;
        std::deque<std::function<void()>> jobs;
        bool stopping = false;
        std::thread thread;
    };

    struct OwnerGate {
        std::mutex mutex;
        LorentzianClassification* owner = nullptr;
        void invalidateOwner() {
            std::lock_guard lock(mutex);
            if (owner) owner->invalidate();
        }
    };

    Impl(LorentzianClassification* parent, MarketDataSource* dataSource,
         InstrumentCatalog availableInstruments, Instrument initialInstrument)
        : source(dataSource), instruments(std::move(availableInstruments)),
          activeInstrument(std::move(initialInstrument)), worker(std::make_shared<Worker>()),
          gate(std::make_shared<OwnerGate>())
    {
        gate->owner = parent;
        if (source) historyApi = std::make_shared<MLHistoricalDataApi>(*source);
    }

    ~Impl() {
        if (gate) {
            std::lock_guard lock(gate->mutex);
            gate->owner = nullptr;
        }
        if (historyApi) {
            std::vector<std::uint64_t> generations;
            {
                std::lock_guard lock(statesMutex);
                for (const auto& [key, state] : states) {
                    (void)key;
                    std::lock_guard stateLock(state->mutex);
                    if (state->historyGeneration) generations.push_back(state->historyGeneration);
                }
            }
            for (const auto generation : generations) historyApi->cancel(generation);
        }
    }

    Instrument resolveInstrument(std::string_view symbol) const {
        for (const auto& candidate : instruments.all()) {
            if (candidate.symbol == symbol && candidate.exchange == activeInstrument.exchange) return candidate;
        }
        for (const auto& candidate : instruments.all()) if (candidate.symbol == symbol) return candidate;
        if (activeInstrument.symbol == symbol) return activeInstrument;
        Instrument fallback = instrumentFromCacheKey(symbol);
        if (fallback.symbol == symbol) fallback = instrumentFromCacheKey(activeInstrument.cacheKey());
        return fallback;
    }

    std::shared_ptr<State> getState(const Instrument& instrument, Timeframe timeframe, int neighbors) {
        const std::string key = instrument.cacheKey() + "@" + std::to_string(timeframe.secondsCount());
        std::lock_guard lock(statesMutex);
        const auto found = states.find(key);
        if (found != states.end()) return found->second;
        auto state = std::make_shared<State>(key, instrument, timeframe, neighbors);
        states.emplace(key, state);
        return state;
    }

    void syncNeighbors(const std::shared_ptr<State>& state, int neighbors) {
        bool shouldRebuild = false;
        {
            std::lock_guard lock(state->mutex);
            state->neighborsCount = neighbors;
            if (state->appliedNeighborsCount == neighbors || state->queuedNeighborsCount == neighbors) return;
            shouldRebuild = state->ready;
            if (shouldRebuild) state->queuedNeighborsCount = neighbors;
            if (!shouldRebuild) state->status = "Loading history";
        }
        if (!shouldRebuild) return;
        worker->submit([state, neighbors, gate = std::weak_ptr<OwnerGate>(gate)] {
            state->rebuild(neighbors);
            if (const auto notify = gate.lock()) notify->invalidateOwner();
        });
    }

    static std::vector<ml::lc::Bar> toModelBars(const std::vector<Candle>& candles)
    {
        std::vector<ml::lc::Bar> bars;
        bars.reserve(candles.size());
        for (const auto& candle : candles) {
            if (!validCandle(candle)) continue;
            bars.push_back({std::to_string(candle.openTime), candle.open,
                            candle.high, candle.low, candle.close});
        }
        return bars;
    }

    static TimestampNs timeOf(const ml::lc::Bar& bar)
    {
        try { return std::stoll(bar.time); }
        catch (...) { return 0; }
    }

    static void receiveHistory(const std::weak_ptr<Worker>& weakWorker,
                               const std::weak_ptr<MLHistoricalDataApi>& weakApi,
                               const std::weak_ptr<OwnerGate>& weakGate,
                               const std::shared_ptr<State>& state,
                               MLHistoryResult result)
    {
        const std::size_t count = result.history.candles.size();
        bool retryMaximum = false;
        {
            std::lock_guard lock(state->mutex);
            state->receivedBars = count;
            retryMaximum = count < kMinimumHistoryBars && state->historyAttempt == 0;
            if (retryMaximum) state->historyAttempt = 1;
        }
        if (retryMaximum) {
            if (const auto api = weakApi.lock()) {
                const auto generation = api->requestMaxAvailable(state->instrument, state->timeframe,
                    [weakWorker, weakApi, weakGate, state](MLHistoryResult next) mutable {
                        receiveHistory(weakWorker, weakApi, weakGate, state, std::move(next));
                    });
                std::lock_guard lock(state->mutex);
                state->historyGeneration = generation;
                state->status = "Expanding history request";
                return;
            }
        }

        if (const auto background = weakWorker.lock()) {
            background->submit([state, weakGate, history = std::move(result.history)]() mutable {
                std::vector<Candle> candles = std::move(history.candles);
                std::sort(candles.begin(), candles.end(), [](const Candle& a, const Candle& b) {
                    return a.openTime < b.openTime;
                });
                candles.erase(std::unique(candles.begin(), candles.end(), [](const Candle& a, const Candle& b) {
                    return a.openTime == b.openTime;
                }), candles.end());
                const TimestampNs now = nowNs();
                const TimestampNs interval = state->timeframe.nanoseconds();
                candles.erase(std::remove_if(candles.begin(), candles.end(), [&](const Candle& candle) {
                    return !validCandle(candle) || candle.openTime + interval > now;
                }), candles.end());

                auto bars = toModelBars(candles);
                int neighbors = 8;
                {
                    std::lock_guard lock(state->mutex);
                    neighbors = state->neighborsCount;
                }
                ml::lc::Settings settings;
                settings.neighborsCount = neighbors;
                state->classifier.reset(bars, settings);
                std::vector<LorentzianSignal> signals;
                std::vector<LorentzianBarResult> barResults;
                const auto& results = state->classifier.results();
                const auto& modelBars = state->classifier.bars();
                barResults.reserve(results.size());
                for (std::size_t i = 0; i < results.size(); ++i) {
                    const TimestampNs time = timeOf(modelBars[i]);
                    barResults.push_back({time, results[i].prediction, results[i].signal,
                        results[i].kernel, results[i].startLong, results[i].startShort});
                    if (results[i].startLong || results[i].startShort)
                        signals.push_back({time,
                            results[i].startLong ? LorentzianSignalDirection::Long : LorentzianSignalDirection::Short,
                            results[i].prediction, results[i].kernel});
                }
                {
                    std::lock_guard lock(state->mutex);
                    state->receivedBars = bars.size();
                    state->lastQueuedTime = candles.empty() ? 0 : candles.back().openTime;
                    state->signals = std::move(signals);
                    state->results = std::move(barResults);
                    state->appliedNeighborsCount = neighbors;
                    state->queuedNeighborsCount = neighbors;
                    state->ready = true;
                    state->historyFailed = !history.success;
                    if (!history.success) state->status = "History request failed";
                    else if (bars.size() < kMinimumHistoryBars)
                        state->status = "Waiting for 2,000 candles (" + std::to_string(bars.size()) + ")";
                    else state->status = "Ready";
                    ++state->revision;
                }
                if (const auto gate = weakGate.lock()) gate->invalidateOwner();
            });
        }
    }

    void startHistory(const std::shared_ptr<State>& state, const CandleSeries& series)
    {
        {
            std::lock_guard lock(state->mutex);
            if (state->requested) return;
            state->requested = true;
            state->status = source ? "Loading at least 2,000 candles" : "Using chart history";
        }
        if (!historyApi) {
            MLHistoryResult result;
            result.instrument = state->instrument;
            result.timeframe = state->timeframe;
            result.history.candles = series.candles();
            result.history.success = true;
            receiveHistory(worker, historyApi, gate, state, std::move(result));
            return;
        }
        const auto days = timeframeLookbackDays(state->timeframe).value_or(365);
        const auto lookback = std::chrono::hours{24 * days};
        const auto generation = historyApi->requestLookback(state->instrument, state->timeframe,
            std::chrono::duration_cast<std::chrono::nanoseconds>(lookback),
            [weakWorker = std::weak_ptr<Worker>(worker), weakApi = std::weak_ptr<MLHistoricalDataApi>(historyApi),
             weakGate = std::weak_ptr<OwnerGate>(gate), state](MLHistoryResult result) mutable {
                receiveHistory(weakWorker, weakApi, weakGate, state, std::move(result));
            });
        std::lock_guard lock(state->mutex);
        state->historyGeneration = generation;
    }

    void syncClosedCandles(const std::shared_ptr<State>& state, const CandleSeries& series)
    {
        std::vector<Candle> appended;
        {
            std::lock_guard lock(state->mutex);
            if (!state->ready || series.empty()) return;
            const auto& candles = series.candles();
            const auto first = std::upper_bound(candles.begin(), candles.end(), state->lastQueuedTime,
                [](TimestampNs time, const Candle& candle) { return time < candle.openTime; });
            const TimestampNs now = nowNs();
            const TimestampNs interval = state->timeframe.nanoseconds();
            for (auto it = first; it != candles.end(); ++it) {
                const auto index = static_cast<std::size_t>(it - candles.begin());
                const bool closed = index + 1 < candles.size() || it->openTime + interval <= now;
                if (!closed) break;
                state->lastQueuedTime = it->openTime;
                if (validCandle(*it)) appended.push_back(*it);
            }
        }
        if (appended.empty()) return;
        worker->submit([state, gate = std::weak_ptr<OwnerGate>(gate), appended = std::move(appended)]() mutable {
            std::vector<LorentzianSignal> newSignals;
            std::vector<LorentzianBarResult> newResults;
            newResults.reserve(appended.size());
            for (const auto& candle : appended) {
                ml::lc::Bar bar{std::to_string(candle.openTime), candle.open,
                                candle.high, candle.low, candle.close};
                const auto result = state->classifier.append(bar);
                newResults.push_back({candle.openTime, result.prediction, result.signal,
                    result.kernel, result.startLong, result.startShort});
                if (result.startLong || result.startShort) {
                    newSignals.push_back({candle.openTime,
                        result.startLong ? LorentzianSignalDirection::Long : LorentzianSignalDirection::Short,
                        result.prediction, result.kernel});
                }
            }
            {
                std::lock_guard lock(state->mutex);
                state->receivedBars += appended.size();
                state->signals.insert(state->signals.end(), newSignals.begin(), newSignals.end());
                state->results.insert(state->results.end(), newResults.begin(), newResults.end());
                state->status = state->receivedBars < kMinimumHistoryBars
                    ? "Waiting for 2,000 candles (" + std::to_string(state->receivedBars) + ")" : "Ready";
                ++state->revision;
            }
            if (const auto notify = gate.lock()) notify->invalidateOwner();
        });
    }

    MarketDataSource* source = nullptr;
    InstrumentCatalog instruments;
    Instrument activeInstrument;
    std::mutex contextMutex;
    std::unordered_map<std::string, std::shared_ptr<State>> states;
    std::mutex statesMutex;
    std::shared_ptr<Worker> worker;
    std::shared_ptr<OwnerGate> gate;
    std::shared_ptr<MLHistoricalDataApi> historyApi;
    std::shared_ptr<State> activeState;
    std::string activeKey;
    std::uint64_t renderedRevision = 0;
};

LorentzianClassification::LorentzianClassification(MarketDataSource* source,
    InstrumentCatalog instruments, Instrument initialInstrument)
    : m_impl(std::make_unique<Impl>(this, source, std::move(instruments), std::move(initialInstrument)))
{
    addIntParam("Neighbors Count", &m_neighborsCount, 1, 100);
    addColorParam("Rising / Long color", &m_risingColor);
    addColorParam("Falling / Short color", &m_fallingColor);
}

LorentzianClassification::~LorentzianClassification() = default;

void LorentzianClassification::setActiveSymbol(std::string_view symbol)
{
    std::lock_guard lock(m_impl->contextMutex);
    if (m_impl->activeInstrument.symbol == symbol) return;
    const auto previousExchange = m_impl->activeInstrument.exchange;
    for (const auto& candidate : m_impl->instruments.all()) {
        if (candidate.symbol != symbol) continue;
        if (candidate.exchange == previousExchange) {
            m_impl->activeInstrument = candidate;
            invalidate();
            return;
        }
    }
    for (const auto& candidate : m_impl->instruments.all()) {
        if (candidate.symbol == symbol) {
            m_impl->activeInstrument = candidate;
            invalidate();
            return;
        }
    }
    m_impl->activeInstrument.symbol = std::string(symbol);
    m_impl->activeInstrument.name = std::string(symbol);
    m_impl->activeInstrument.id.clear();
    invalidate();
}

void LorentzianClassification::computeAll(const CandleSeries& series)
{
    const auto days = timeframeLookbackDays(series.timeframe());
    if (!days) {
        m_status = "Supports 1m, 5m, 15m, 1h";
        m_signals.clear();
        return;
    }

    Instrument instrument;
    {
        std::lock_guard lock(m_impl->contextMutex);
        instrument = m_impl->activeInstrument;
    }
    if (instrument.symbol.empty()) {
        m_status = "Select a symbol";
        return;
    }
    const std::string stateKey = instrument.cacheKey() + "@" + std::to_string(series.timeframe().secondsCount());
    auto state = m_impl->getState(instrument, series.timeframe(), m_neighborsCount);
    {
        std::lock_guard lock(m_impl->contextMutex);
        m_impl->activeKey = stateKey;
        m_impl->activeState = state;
    }
    m_impl->startHistory(state, series);
    m_impl->syncNeighbors(state, m_neighborsCount);
    m_impl->syncClosedCandles(state, series);

    std::vector<LorentzianSignal> signals;
    std::vector<LorentzianBarResult> barResults;
    {
        std::lock_guard lock(state->mutex);
        m_status = state->status;
        if (state->receivedBars >= kMinimumHistoryBars) {
            signals = state->signals;
            barResults = state->results;
        }
        m_impl->renderedRevision = state->revision;
    }
    m_signals = signals;
    m_barResults = barResults;
    m_pendingLines.clear();
    const auto& candles = series.candles();
    struct KernelPoint { std::size_t index; double value; };
    std::vector<KernelPoint> kernelPoints;
    kernelPoints.reserve(std::min(candles.size(), barResults.size()));
    auto result = barResults.begin();
    for (std::size_t index = 0; index < candles.size() && result != barResults.end(); ++index) {
        while (result != barResults.end() && result->time < candles[index].openTime) ++result;
        if (result == barResults.end()) break;
        if (result->time == candles[index].openTime && std::isfinite(result->kernel))
            kernelPoints.push_back({index, result->kernel});
    }

    std::vector<IndicatorPoint> run;
    bool runRising = true;
    const auto flushRun = [&] {
        if (run.size() < 2) { run.clear(); return; }
        IndicatorLine line;
        line.color = runRising ? m_risingColor : m_fallingColor;
        line.lineWidth = 2.0f;
        line.label = "Lorentzian Kernel";
        line.points = std::move(run);
        m_pendingLines.push_back(std::move(line));
        run.clear();
    };
    for (std::size_t i = 1; i < kernelPoints.size(); ++i) {
        const auto& previous = kernelPoints[i - 1];
        const auto& current = kernelPoints[i];
        const bool rising = current.value >= previous.value;
        if (i == 1 || run.empty()) {
            runRising = rising;
            run.push_back({previous.index, previous.value});
        } else if (rising != runRising) {
            flushRun();
            runRising = rising;
            run.push_back({previous.index, previous.value});
        }
        run.push_back({current.index, current.value});
    }
    flushRun();
}

void LorentzianClassification::onSettingsChanged()
{
    m_neighborsCount = std::clamp(m_neighborsCount, 1, 100);
}

bool LorentzianClassification::computeIncremental(const CandleSeries& series, std::size_t)
{
    computeAll(series);
    return true;
}

std::string LorentzianClassification::legendLabel(const CandleSeries&) const
{
    if (m_status != "Ready") return "Lorentzian: " + m_status;
    if (m_signals.empty()) return "Lorentzian: no signal";
    return m_signals.back().direction == LorentzianSignalDirection::Long
        ? "Lorentzian: LONG" : "Lorentzian: SHORT";
}

} // namespace vc
