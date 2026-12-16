#include "indicators/ml/Venom930Breakout.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <utility>

#include <imgui.h>

#include "data/CandleSeries.h"
#include "data/MarketDataSource.h"
#include "indicators/ml/MLHistoricalDataApi.h"
#include "indicators/ml/Venom930BreakoutCore.h"
#include "utils/Log.h"
#include "utils/TimeUtils.h"

namespace vc {
namespace {

TimestampNs nowNs()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

bool validCandle(const Candle& candle)
{
    return std::isfinite(candle.open) && std::isfinite(candle.high) &&
        std::isfinite(candle.low) && std::isfinite(candle.close) &&
        std::isfinite(candle.volume) && candle.open > 0.0 && candle.high > 0.0 &&
        candle.low > 0.0 && candle.close > 0.0;
}

std::optional<ml::ivb::Bar> toIstBar(const Candle& candle)
{
    if (!validCandle(candle)) return std::nullopt;
    const auto local = timeutil::toCivil(candle.openTime, 330);
    const int minute = local.hour * 60 + local.minute;
    if (minute < 555 || minute > 929) return std::nullopt;
    return ml::ivb::Bar{
        local.year * 10000 + local.month * 100 + local.day,
        minute, candle.open, candle.high, candle.low, candle.close, candle.volume};
}

bool sameBar(const ml::ivb::Bar& lhs, const ml::ivb::Bar& rhs)
{
    return lhs.ymd == rhs.ymd && lhs.minute == rhs.minute && lhs.open == rhs.open &&
        lhs.high == rhs.high && lhs.low == rhs.low && lhs.close == rhs.close && lhs.volume == rhs.volume;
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

struct Venom930Breakout::Impl {
    static constexpr int kRequestedHistoryDays = 365 * 2;

    struct State {
        State(std::string stateKey, Instrument stateInstrument, Timeframe stateTimeframe)
            : key(std::move(stateKey)), instrument(std::move(stateInstrument)), timeframe(stateTimeframe) {}

        std::string key;
        Instrument instrument;
        Timeframe timeframe;
        std::mutex mutex;
        bool historyRequested = false;
        bool historyReady = false;
        bool building = false;
        std::uint64_t inputRevision = 0;
        std::uint64_t historyGeneration = 0;
        std::uint64_t historyRequestToken = 0;
        bool maxHistoryFallbackAttempted = false;
        std::string status = "Loading history";
        std::map<TimestampNs, ml::ivb::Bar> historyBars;
        std::map<TimestampNs, ml::ivb::Bar> chartBars;
        std::vector<ml::ivb::Bar> pendingBars;
        std::vector<Venom930DayLevels> levels;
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
        Venom930Breakout* owner = nullptr;
        void invalidateOwner() {
            std::lock_guard lock(mutex);
            if (owner) owner->invalidate();
        }
    };

    Impl(Venom930Breakout* parent, MarketDataSource* dataSource,
         InstrumentCatalog availableInstruments, Instrument initialInstrument)
        : source(dataSource), instruments(std::move(availableInstruments)),
          activeInstrument(std::move(initialInstrument)), worker(std::make_shared<Worker>()),
          gate(std::make_shared<OwnerGate>())
    {
        gate->owner = parent;
        if (source) historyApi = std::make_shared<MLHistoricalDataApi>(*source);
    }

    ~Impl() {
        {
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

    std::shared_ptr<State> getState(const Instrument& instrument, Timeframe timeframe) {
        const std::string key = instrument.cacheKey() + "@" + std::to_string(timeframe.secondsCount());
        std::lock_guard lock(statesMutex);
        const auto found = states.find(key);
        if (found != states.end()) return found->second;
        auto state = std::make_shared<State>(key, instrument, timeframe);
        states.emplace(key, state);
        return state;
    }

    static std::vector<ml::ivb::Bar> mergedBarsLocked(const State& state)
    {
        std::map<TimestampNs, ml::ivb::Bar> merged = state.historyBars;
        for (const auto& [time, bar] : state.chartBars) merged[time] = bar;
        std::vector<ml::ivb::Bar> bars;
        bars.reserve(merged.size());
        for (const auto& [time, bar] : merged) {
            (void)time;
            bars.push_back(bar);
        }
        return bars;
    }

    static void dispatchBuild(const std::weak_ptr<Worker>& weakWorker,
                              const std::weak_ptr<OwnerGate>& weakGate,
                              const std::shared_ptr<State>& state)
    {
        std::vector<ml::ivb::Bar> input;
        std::uint64_t revision = 0;
        {
            std::lock_guard lock(state->mutex);
            input = state->pendingBars;
            revision = state->inputRevision;
            state->status = "Calculating day levels";
        }
        const auto background = weakWorker.lock();
        if (!background) return;
        background->submit([state, input = std::move(input), revision, weakGate, weakWorker]() mutable {
            std::vector<Venom930DayLevels> levels;
            bool failed = false;
            try {
                const auto calculated = ml::ivb::calculate(input);
                levels.reserve(calculated.size());
                for (const auto& day : calculated) {
                    Venom930DayLevels result;
                    result.ymd = day.ymd;
                    result.orh = day.orh;
                    result.orl = day.orl;
                    result.mid = day.mid;
                    result.stopUpBreak = day.stopUpBreak;
                    result.stopDownBreak = day.stopDownBreak;
                    result.projections.reserve(day.projections.size());
                    for (const auto& projection : day.projections)
                        result.projections.push_back({projection.withMove, projection.price, projection.probability});
                    levels.push_back(std::move(result));
                }
            } catch (...) {
                failed = true;
            }

            bool runAgain = false;
            {
                std::lock_guard lock(state->mutex);
                if (!failed) state->levels = std::move(levels);
                if (state->inputRevision != revision) {
                    runAgain = true;
                } else {
                    state->building = false;
                    state->status = failed ? "Calculation failed"
                        : (state->levels.empty() ? "Waiting for enough history" : "Ready");
                }
            }
            if (const auto notify = weakGate.lock()) notify->invalidateOwner();
            if (runAgain) {
                if (!weakWorker.expired()) dispatchBuild(weakWorker, weakGate, state);
            }
        });
    }

    void queueBuild(const std::shared_ptr<State>& state, std::vector<ml::ivb::Bar> bars)
    {
        bool dispatch = false;
        {
            std::lock_guard lock(state->mutex);
            state->pendingBars = std::move(bars);
            ++state->inputRevision;
            if (!state->building) {
                state->building = true;
                dispatch = true;
            }
        }
        if (dispatch) dispatchBuild(worker, gate, state);
    }

    static std::uint64_t issueHistoryRequest(const std::weak_ptr<MLHistoricalDataApi>& weakApi,
                                    const std::weak_ptr<Worker>& weakWorker,
                                    const std::weak_ptr<OwnerGate>& weakGate,
                                    const std::shared_ptr<State>& state,
                                    std::uint64_t requestToken, bool useBrokerMaximum)
    {
        const auto api = weakApi.lock();
        if (!api) return 0;
        const auto onComplete = [state, requestToken, useBrokerMaximum, weakApi, weakWorker, weakGate]
            (MLHistoryResult result) mutable {
            const auto& candles = result.history.candles;
            TimestampNs oldest = 0;
            TimestampNs newest = 0;
            for (const auto& candle : candles) {
                if (oldest == 0 || candle.openTime < oldest) oldest = candle.openTime;
                newest = std::max(newest, candle.openTime);
            }
            constexpr double kNsPerDay = 86'400.0 * 1'000'000'000.0;
            const double coveredDays = oldest != 0 && newest >= oldest
                ? static_cast<double>(newest - oldest) / kNsPerDay : 0.0;
            log::info("Venom 930 history request completed: symbol=%s timeframe=%s request=%s requested_days=%s success=%s candles=%zu covered_days=%.1f",
                state->instrument.symbol.c_str(), state->timeframe.toString().c_str(),
                useBrokerMaximum ? "broker_maximum" : "two_year_window",
                useBrokerMaximum ? "broker_maximum" : "730",
                result.history.success ? "yes" : "no", candles.size(), coveredDays);

            bool retryAtBrokerMaximum = false;
            {
                std::lock_guard lock(state->mutex);
                if (state->historyRequestToken != requestToken) return;
                if ((!result.history.success || result.history.candles.empty()) &&
                    !useBrokerMaximum && !state->maxHistoryFallbackAttempted) {
                    state->maxHistoryFallbackAttempted = true;
                    state->status = "Two-year request failed; trying broker maximum";
                    retryAtBrokerMaximum = true;
                }
            }
            if (retryAtBrokerMaximum) {
                issueHistoryRequest(weakApi, weakWorker, weakGate, state, requestToken, true);
                return;
            }

            std::map<TimestampNs, ml::ivb::Bar> received;
            const TimestampNs now = nowNs();
            const TimestampNs interval = state->timeframe.nanoseconds();
            if (result.history.success) {
                for (const auto& candle : result.history.candles) {
                    if (candle.openTime + interval > now) continue;
                    if (auto bar = toIstBar(candle)) received.emplace(candle.openTime, *bar);
                }
            }
            std::vector<ml::ivb::Bar> bars;
            {
                std::lock_guard lock(state->mutex);
                if (state->historyRequestToken != requestToken) return;
                state->historyBars = std::move(received);
                state->historyReady = true;
                if (!result.history.success) state->status = "History request failed; using chart data";
                bars = mergedBarsLocked(*state);
            }
            if (!bars.empty()) {
                bool dispatch = false;
                {
                    std::lock_guard lock(state->mutex);
                    state->pendingBars = std::move(bars);
                    ++state->inputRevision;
                    if (!state->building) { state->building = true; dispatch = true; }
                }
                if (dispatch) dispatchBuild(weakWorker, weakGate, state);
            } else if (const auto notify = weakGate.lock()) {
                notify->invalidateOwner();
            }
        };

        const std::uint64_t generation = useBrokerMaximum
            ? api->requestMaxAvailable(state->instrument, state->timeframe, onComplete)
            : api->requestLookback(state->instrument, state->timeframe,
                std::chrono::hours{24 * kRequestedHistoryDays}, onComplete);
        {
            std::lock_guard lock(state->mutex);
            if (state->historyRequestToken == requestToken) state->historyGeneration = generation;
        }
        return generation;
    }

    void requestHistory(const std::shared_ptr<State>& state, bool force)
    {
        if (!historyApi) {
            std::vector<ml::ivb::Bar> bars;
            {
                std::lock_guard lock(state->mutex);
                if (state->historyReady && !force) return;
                state->historyRequested = true;
                state->historyReady = true;
                state->status = "Using chart history";
                bars = mergedBarsLocked(*state);
            }
            if (!bars.empty()) queueBuild(state, std::move(bars));
            return;
        }

        std::uint64_t previousGeneration = 0;
        std::uint64_t requestToken = 0;
        {
            std::lock_guard lock(state->mutex);
            if (state->historyRequested && !force) return;
            previousGeneration = state->historyGeneration;
            requestToken = ++state->historyRequestToken;
            state->maxHistoryFallbackAttempted = false;
            state->historyRequested = true;
            state->historyReady = false;
            state->status = force ? "Refreshing two years of history" : "Loading two years of history";
        }
        if (previousGeneration) historyApi->cancel(previousGeneration);
        (void)issueHistoryRequest(historyApi, worker, gate, state, requestToken, false);
    }

    void updateChartBars(const std::shared_ptr<State>& state, const CandleSeries& series)
    {
        bool changed = false;
        const TimestampNs now = nowNs();
        const TimestampNs interval = series.timeframe().nanoseconds();
        {
            std::lock_guard lock(state->mutex);
            const auto& candles = series.candles();
            for (std::size_t i = 0; i < candles.size(); ++i) {
                const auto& candle = candles[i];
                if (candle.openTime + interval > now) continue;
                const auto bar = toIstBar(candle);
                if (!bar) continue;
                const auto found = state->chartBars.find(candle.openTime);
                if (found == state->chartBars.end() || !sameBar(found->second, *bar)) {
                    state->chartBars[candle.openTime] = *bar;
                    changed = true;
                }
            }
            if (changed && (state->historyReady || !source))
                state->status = "Updating historical levels";
            else changed = false;
        }
        if (changed) {
            std::vector<ml::ivb::Bar> bars;
            {
                std::lock_guard lock(state->mutex);
                bars = mergedBarsLocked(*state);
            }
            if (!bars.empty()) queueBuild(state, std::move(bars));
        }
    }

    void refreshActive()
    {
        std::shared_ptr<State> state;
        {
            std::lock_guard lock(contextMutex);
            state = activeState;
        }
        if (state) requestHistory(state, true);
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
};

Venom930Breakout::Venom930Breakout(MarketDataSource* source, InstrumentCatalog instruments,
    Instrument initialInstrument)
    : m_impl(std::make_unique<Impl>(this, source, std::move(instruments), std::move(initialInstrument)))
{
    addBoolParam("Show Opening Range", &m_showOpeningRange);
    addBoolParam("Show Midpoint", &m_showMidpoint);
    addBoolParam("Show Projections", &m_showProjections);
    addBoolParam("Show Protection", &m_showProtection);
    addColorParam("Opening range color", &m_openingRangeColor);
    addColorParam("With-move color", &m_withMoveColor);
    addColorParam("Against-move color", &m_againstMoveColor);
    addColorParam("Protection color", &m_protectionColor);
}

Venom930Breakout::~Venom930Breakout() = default;

void Venom930Breakout::setActiveSymbol(std::string_view symbol)
{
    std::lock_guard lock(m_impl->contextMutex);
    if (m_impl->activeInstrument.symbol == symbol) return;
    const Instrument resolved = m_impl->resolveInstrument(symbol);
    m_impl->activeInstrument = resolved;
    m_levels.clear();
    m_status = "Loading history";
    invalidate();
}

void Venom930Breakout::computeAll(const CandleSeries& series)
{
    const auto seconds = series.timeframe().secondsCount();
    if (seconds != 60 && seconds != 300) {
        m_status = "Supports 1m and 5m";
        m_levels.clear();
        return;
    }

    Instrument instrument;
    {
        std::lock_guard lock(m_impl->contextMutex);
        instrument = m_impl->activeInstrument;
    }
    if (instrument.symbol.empty()) {
        m_status = "Select a symbol";
        m_levels.clear();
        return;
    }

    auto state = m_impl->getState(instrument, series.timeframe());
    {
        std::lock_guard lock(m_impl->contextMutex);
        m_impl->activeState = state;
    }
    m_impl->updateChartBars(state, series);
    m_impl->requestHistory(state, false);
    {
        std::lock_guard lock(state->mutex);
        m_status = state->status;
        m_levels = state->levels;
    }
}

bool Venom930Breakout::computeIncremental(const CandleSeries& series, std::size_t)
{
    computeAll(series);
    return true;
}

std::string Venom930Breakout::legendLabel(const CandleSeries&) const
{
    return "Venom 930: " + m_status;
}

bool Venom930Breakout::drawSettingsUi()
{
    const bool changed = Indicator::drawSettingsUi();
    ImGui::Separator();
    ImGui::TextDisabled("%s", m_status.c_str());
    if (ImGui::Button("Refresh two-year history")) refresh();
    return changed;
}

void Venom930Breakout::refresh()
{
    m_impl->refreshActive();
}

} // namespace vc
