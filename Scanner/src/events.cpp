#include "venom/scanner/events.h"

#include "internal/json.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <mutex>
#include <string>
#include <utility>

namespace vc::scanner {
namespace {

using detail::Json;

Json valueJson(Value value)
{
    if (!value.valid || !std::isfinite(value.number)) return Json(nullptr);
    return Json(value.number);
}

Value valueFromJson(const Json& json)
{
    if (!json.isNumber()) return Value::missing();
    return Value::of(json.asDouble());
}

TimestampNs parseTimestamp(const Json& value)
{
    if (value.isString()) {
        const std::string text = value.asString();
        char* end = nullptr;
        const long long parsed = std::strtoll(text.c_str(), &end, 10);
        if (end && *end == '\0') return static_cast<TimestampNs>(parsed);
        return kNoTimestamp;
    }
    if (value.isNumber()) return static_cast<TimestampNs>(value.asDouble());
    return kNoTimestamp;
}

std::uint64_t elapsedNs(std::chrono::steady_clock::time_point start)
{
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - start)
            .count());
}

} // namespace

struct EventDrivenScanner::Impl {
    struct State {
        bool active = false;
        EventType lastType = EventType::Update;
        TimestampNs lastEntry = kNoTimestamp;
        TimestampNs lastExit = kNoTimestamp;
        TimestampNs lastEvent = kNoTimestamp;
        Value entryValue;
        Value exitValue;
    };

    Impl(ScannerConfig value, EventRule eventRule)
        : config(std::move(value)), rule(std::move(eventRule)), scanner(config)
    {
    }

    ScannerConfig config;
    EventRule rule;
    Scanner scanner;
    EventStats stats;
    std::unordered_map<InstrumentId, State> states;
    mutable std::mutex mutex;
};

EventDrivenScanner::EventDrivenScanner(ScannerConfig config, EventRule rule)
    : m_impl(std::make_unique<Impl>(std::move(config), std::move(rule)))
{
}

EventDrivenScanner::~EventDrivenScanner() = default;

Result<std::vector<ScannerEvent>> EventDrivenScanner::update(
    const Universe& universe,
    const MarketDataStore& market,
    const FundamentalStore* fundamentals,
    const OptionsData* options,
    TimestampNs now,
    std::span<const InstrumentId> changed)
{
    std::lock_guard lock(m_impl->mutex);
    const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();

    if (m_impl->rule.entry.empty()) {
        return std::string("event rule entry expression is not compiled");
    }

    std::vector<InstrumentId> ids;
    if (!changed.empty()) {
        ids.assign(changed.begin(), changed.end());
    } else {
        ids = universe.ids();
    }

    Universe scanUniverse("EVENT", std::move(ids));

    ScannerDefinition definition;
    definition.name = m_impl->rule.name.empty() ? "event" : m_impl->rule.name;
    definition.filter = m_impl->rule.entry;
    definition.filterText = m_impl->rule.entry.text();
    definition.includeValues = true;
    definition.values.push_back(NamedExpression{"entry", definition.filterText, m_impl->rule.entry});
    if (!m_impl->rule.exit.empty()) {
        definition.values.push_back(
            NamedExpression{"exit", m_impl->rule.exit.text(), m_impl->rule.exit});
    }

    RunOptions runOptions;
    runOptions.asOf = now;
    runOptions.warmupBars = m_impl->config.warmupBars;
    runOptions.returnAll = true;
    runOptions.includeValues = true;
    runOptions.parallel = m_impl->config.parallel;

    auto scanned = m_impl->scanner.run(definition, scanUniverse, market, fundamentals, options,
                                       runOptions);
    if (!scanned) return scanned.error();

    std::vector<ScannerEvent> events;
    events.reserve(scanned.value().rows.size());

    for (const InstrumentResult& row : scanned.value().rows) {
        ++m_impl->stats.evaluated;
        Impl::State& state = m_impl->states[row.id];

        Value entryValue = row.filterValue;
        Value exitValue;
        for (const ConditionValue& value : row.values) {
            if (value.name == "exit") exitValue = value.value;
            else if (value.name == "entry") entryValue = value.value;
        }

        const TimestampNs timestamp = now != kNoTimestamp ? now : row.timestamp;
        const bool entryNow = entryValue.valid && entryValue.number != 0.0;
        const bool exitNow = m_impl->rule.exit.empty()
                                 ? !entryNow
                                 : (exitValue.valid && exitValue.number != 0.0);

        const auto cooldownNs = static_cast<TimestampNs>(m_impl->rule.cooldownMs) * 1'000'000LL;
        const auto reentryNs = static_cast<TimestampNs>(m_impl->rule.reentryDelayMs) * 1'000'000LL;
        const bool inCooldown = cooldownNs > 0 && state.lastEvent != kNoTimestamp &&
                                timestamp != kNoTimestamp && timestamp - state.lastEvent < cooldownNs;

        auto emit = [&](EventType type) {
            if (m_impl->rule.duplicateSuppression && state.lastEvent == timestamp &&
                state.lastType == type && timestamp != kNoTimestamp) {
                ++m_impl->stats.suppressed;
                return;
            }
            ScannerEvent event;
            event.id = row.id;
            event.symbol = row.symbol;
            event.type = type;
            event.timestamp = timestamp;
            event.entryValue = entryValue;
            event.exitValue = exitValue;
            event.score = row.score;
            event.rule = definition.name;
            events.push_back(std::move(event));
            state.lastEvent = timestamp;
            state.lastType = type;
        };

        bool emitted = false;
        if (m_impl->rule.mode == EventMode::Level) {
            if (entryNow) {
                if (!inCooldown) {
                    emit(EventType::Level);
                    ++m_impl->stats.levels;
                    emitted = true;
                } else {
                    ++m_impl->stats.suppressed;
                }
                state.active = true;
                state.lastEntry = timestamp;
            } else if (state.active) {
                emit(EventType::Exit);
                ++m_impl->stats.exited;
                emitted = true;
                state.active = false;
                state.lastExit = timestamp;
            }
        } else {
            if (entryNow && !state.active) {
                const bool reentryBlocked = reentryNs > 0 && state.lastExit != kNoTimestamp &&
                                            timestamp != kNoTimestamp &&
                                            timestamp - state.lastExit < reentryNs;
                if (!inCooldown && !reentryBlocked) {
                    emit(EventType::Enter);
                    ++m_impl->stats.entered;
                    emitted = true;
                    state.active = true;
                    state.lastEntry = timestamp;
                } else {
                    ++m_impl->stats.suppressed;
                }
            } else if (!entryNow && state.active) {
                if (exitNow) {
                    emit(EventType::Exit);
                    ++m_impl->stats.exited;
                    emitted = true;
                    state.active = false;
                    state.lastExit = timestamp;
                }
            }
        }

        state.entryValue = entryValue;
        state.exitValue = exitValue;

        if (!emitted && !changed.empty()) {
            ScannerEvent event;
            event.id = row.id;
            event.symbol = row.symbol;
            event.type = EventType::Update;
            event.timestamp = timestamp;
            event.entryValue = entryValue;
            event.exitValue = exitValue;
            event.score = row.score;
            event.rule = definition.name;
            events.push_back(std::move(event));
        }
    }

    m_impl->stats.elapsedNs = elapsedNs(start);
    return events;
}

void EventDrivenScanner::reset()
{
    std::lock_guard lock(m_impl->mutex);
    m_impl->states.clear();
    m_impl->stats = {};
}

void EventDrivenScanner::reset(InstrumentId id)
{
    std::lock_guard lock(m_impl->mutex);
    m_impl->states.erase(id);
}

const EventRule& EventDrivenScanner::rule() const noexcept
{
    return m_impl->rule;
}

const EventStats& EventDrivenScanner::stats() const noexcept
{
    return m_impl->stats;
}

bool EventDrivenScanner::isActive(InstrumentId id) const
{
    std::lock_guard lock(m_impl->mutex);
    auto it = m_impl->states.find(id);
    return it != m_impl->states.end() && it->second.active;
}

std::string EventDrivenScanner::saveStateJson() const
{
    std::lock_guard lock(m_impl->mutex);
    Json::Object root;
    root["rule"] = Json(m_impl->rule.name);

    Json::Object stats;
    stats["evaluated"] = Json(static_cast<double>(m_impl->stats.evaluated));
    stats["entered"] = Json(static_cast<double>(m_impl->stats.entered));
    stats["exited"] = Json(static_cast<double>(m_impl->stats.exited));
    stats["levels"] = Json(static_cast<double>(m_impl->stats.levels));
    stats["suppressed"] = Json(static_cast<double>(m_impl->stats.suppressed));
    root["stats"] = Json(std::move(stats));

    Json::Array states;
    for (const auto& [id, state] : m_impl->states) {
        Json::Object entry;
        entry["id"] = Json(static_cast<double>(id));
        entry["active"] = Json(state.active);
        entry["last_type"] = Json(static_cast<double>(state.lastType));
        entry["last_entry"] = Json(std::to_string(state.lastEntry));
        entry["last_exit"] = Json(std::to_string(state.lastExit));
        entry["last_event"] = Json(std::to_string(state.lastEvent));
        entry["entry"] = valueJson(state.entryValue);
        entry["exit"] = valueJson(state.exitValue);
        states.emplace_back(std::move(entry));
    }
    root["states"] = Json(std::move(states));
    return Json(std::move(root)).dump(2);
}

Result<void> EventDrivenScanner::loadStateJson(std::string_view json)
{
    Json root;
    std::string error;
    if (!Json::parse(json, root, error)) return std::string("event state JSON error: " + error);
    if (!root.isObject()) return std::string("event state root must be an object");

    std::unordered_map<InstrumentId, Impl::State> restored;
    for (const Json& entry : root.at("states").asArray()) {
        if (!entry.isObject()) continue;
        const InstrumentId id = static_cast<InstrumentId>(entry.at("id").asInt(0));
        Impl::State state;
        state.active = entry.at("active").asBool(false);
        state.lastType = static_cast<EventType>(entry.at("last_type").asInt(0));
        state.lastEntry = parseTimestamp(entry.at("last_entry"));
        state.lastExit = parseTimestamp(entry.at("last_exit"));
        state.lastEvent = parseTimestamp(entry.at("last_event"));
        state.entryValue = valueFromJson(entry.at("entry"));
        state.exitValue = valueFromJson(entry.at("exit"));
        restored[id] = state;
    }

    const Json& stats = root.at("stats");
    EventStats parsedStats;
    parsedStats.evaluated = static_cast<std::size_t>(stats.at("evaluated").asInt(0));
    parsedStats.entered = static_cast<std::size_t>(stats.at("entered").asInt(0));
    parsedStats.exited = static_cast<std::size_t>(stats.at("exited").asInt(0));
    parsedStats.levels = static_cast<std::size_t>(stats.at("levels").asInt(0));
    parsedStats.suppressed = static_cast<std::size_t>(stats.at("suppressed").asInt(0));

    std::lock_guard lock(m_impl->mutex);
    m_impl->states = std::move(restored);
    m_impl->stats = parsedStats;
    return ok();
}

Scanner& EventDrivenScanner::scanner() noexcept
{
    return m_impl->scanner;
}

} // namespace vc::scanner
