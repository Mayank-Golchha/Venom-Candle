#include "venom/scanner/scanner.h"

#include "internal/engine.h"
#include "internal/json.h"
#include "internal/thread_pool.h"
#include "venom/scanner/ranking.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace vc::scanner {
namespace {

using detail::Json;
using Clock = std::chrono::steady_clock;

std::string trim(std::string_view text)
{
    std::size_t begin = 0;
    while (begin < text.size() && std::isspace(static_cast<unsigned char>(text[begin]))) ++begin;
    std::size_t end = text.size();
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1]))) --end;
    return std::string(text.substr(begin, end - begin));
}

std::string lower(std::string_view text)
{
    std::string out(text);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

bool startsWith(std::string_view text, std::string_view prefix)
{
    return text.size() >= prefix.size() && text.substr(0, prefix.size()) == prefix;
}

std::string stripComment(std::string_view line)
{
    bool single = false;
    bool doubleQuote = false;
    for (std::size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (c == '\'' && !doubleQuote) single = !single;
        else if (c == '"' && !single) doubleQuote = !doubleQuote;
        if (single || doubleQuote) continue;
        if (c == '#') return std::string(line.substr(0, i));
        if (c == '/' && i + 1 < line.size() && line[i + 1] == '/') {
            return std::string(line.substr(0, i));
        }
    }
    return std::string(line);
}

std::vector<std::string> splitStatements(std::string_view text)
{
    std::vector<std::string> out;
    std::string current;
    bool single = false;
    bool doubleQuote = false;
    for (char c : text) {
        if (c == '\'' && !doubleQuote) single = !single;
        else if (c == '"' && !single) doubleQuote = !doubleQuote;
        if ((c == '\n' || c == '\r' || c == ';') && !single && !doubleQuote) {
            out.push_back(std::move(current));
            current.clear();
        } else {
            current.push_back(c);
        }
    }
    if (!current.empty()) out.push_back(std::move(current));
    return out;
}

std::pair<std::string, std::string> splitWord(std::string_view line)
{
    std::size_t pos = 0;
    while (pos < line.size() && !std::isspace(static_cast<unsigned char>(line[pos]))) ++pos;
    std::string word(line.substr(0, pos));
    std::string rest = pos < line.size() ? trim(line.substr(pos)) : std::string();
    return {word, rest};
}

bool parseBool(std::string_view text, bool fallback)
{
    const std::string value = lower(trim(text));
    if (value == "true" || value == "yes" || value == "on" || value == "1") return true;
    if (value == "false" || value == "no" || value == "off" || value == "0") return false;
    return fallback;
}

bool parseSize(std::string_view text, std::size_t& out)
{
    const std::string value = trim(text);
    if (value.empty()) return false;
    char* end = nullptr;
    const unsigned long long parsed = std::strtoull(value.c_str(), &end, 10);
    if (!end || *end != '\0') return false;
    out = static_cast<std::size_t>(parsed);
    return true;
}

bool parseAssignment(std::string_view text, std::string& name, std::string& expression)
{
    const std::size_t equals = text.find('=');
    if (equals == std::string_view::npos) return false;
    name = trim(text.substr(0, equals));
    expression = trim(text.substr(equals + 1));
    return !name.empty() && !expression.empty();
}

bool stripWeightSuffix(std::string& expression, double& weight)
{
    const std::string lowered = lower(expression);
    const std::string marker = " weight ";
    const std::size_t position = lowered.rfind(marker);
    if (position == std::string::npos) return false;
    const std::string tail = trim(expression.substr(position + marker.size()));
    if (tail.empty()) return false;
    char* end = nullptr;
    const double parsed = std::strtod(tail.c_str(), &end);
    if (!end || *end != '\0' || !std::isfinite(parsed)) return false;
    expression = trim(expression.substr(0, position));
    weight = parsed;
    return !expression.empty();
}

std::string joinFilters(const std::vector<std::string>& filters)
{
    if (filters.empty()) return {};
    if (filters.size() == 1) return filters.front();
    std::string out;
    for (std::size_t i = 0; i < filters.size(); ++i) {
        if (i) out += " and ";
        out += "(" + filters[i] + ")";
    }
    return out;
}

std::string jsonText(const Json& value, std::string_view key)
{
    return value.at(key).asString();
}

} // namespace

// ---------------------------------------------------------------------------
// ScannerDefinition
// ---------------------------------------------------------------------------

Result<ScannerDefinition> ScannerDefinition::fromText(std::string_view text,
                                                       const ScannerConfig& config,
                                                       const IndicatorEngine* indicators)
{
    ScannerDefinition definition;
    std::vector<std::string> filters;

    for (const std::string& statement : splitStatements(text)) {
        const std::string line = trim(stripComment(statement));
        if (line.empty()) continue;

        auto [word, rest] = splitWord(line);
        const std::string key = lower(word);

        if (key == "name") {
            definition.name = rest;
        } else if (key == "universe") {
            definition.universe = rest;
        } else if (key == "filter" || key == "where") {
            if (rest.empty()) return std::string("filter requires an expression");
            filters.push_back(rest);
        } else if (key == "rank") {
            const std::string value = trim(rest);
            const std::string lowered = lower(value);
            if (lowered == "asc" || lowered == "ascending") {
                definition.rankAscending = true;
            } else if (lowered == "desc" || lowered == "descending") {
                definition.rankAscending = false;
            } else {
                std::string expression = value;
                if (startsWith(lowered, "by ")) expression = trim(value.substr(3));
                if (expression.empty()) return std::string("rank requires an expression");
                definition.rankByText = expression;
            }
        } else if (key == "ascending") {
            definition.rankAscending = true;
        } else if (key == "descending") {
            definition.rankAscending = false;
        } else if (key == "limit") {
            if (!parseSize(rest, definition.limit)) return std::string("limit requires a non-negative integer");
        } else if (key == "value") {
            NamedExpression value;
            if (!parseAssignment(rest, value.name, value.text)) {
                return std::string("value requires 'name = expression'");
            }
            definition.values.push_back(std::move(value));
        } else if (key == "score") {
            ScoreComponent component;
            if (!parseAssignment(rest, component.name, component.text)) {
                return std::string("score requires 'name = expression'");
            }
            stripWeightSuffix(component.text, component.weight);
            definition.scoreComponents.push_back(std::move(component));
        } else if (key == "include_values" || key == "include-values" || key == "values") {
            definition.includeValues = parseBool(rest, true);
        } else {
            // A bare expression is treated as an additional filter.
            filters.push_back(line);
        }
    }

    definition.filterText = joinFilters(filters);
    if (definition.name.empty()) definition.name = "scanner";

    IndicatorEngine localEngine;
    const IndicatorEngine& engine = indicators ? *indicators : localEngine;
    auto compiled = definition.compile(config, engine);
    if (!compiled) return compiled.error();
    return definition;
}

Result<ScannerDefinition> ScannerDefinition::fromJson(std::string_view text,
                                                       const ScannerConfig& config,
                                                       const IndicatorEngine* indicators)
{
    Json root;
    std::string error;
    if (!Json::parse(text, root, error)) return std::string("scanner definition JSON error: " + error);
    if (!root.isObject()) return std::string("scanner definition root must be an object");

    ScannerDefinition definition;
    definition.name = jsonText(root, "name");
    definition.universe = jsonText(root, "universe");
    definition.filterText = jsonText(root, "filter");
    if (definition.filterText.empty()) definition.filterText = jsonText(root, "where");
    definition.rankByText = jsonText(root, "rank_by");
    if (definition.rankByText.empty()) definition.rankByText = jsonText(root, "rank");
    definition.rankAscending = root.at("rank_ascending").asBool(false);
    definition.limit = static_cast<std::size_t>(root.at("limit").asInt(0));
    definition.includeValues = root.at("include_values").asBool(true);

    const Json& values = root.at("values");
    if (values.isObject()) {
        for (const auto& [name, value] : values.asObject()) {
            NamedExpression named;
            named.name = name;
            named.text = value.isString() ? value.asString() : value.at("text").asString();
            if (!named.text.empty()) definition.values.push_back(std::move(named));
        }
    } else if (values.isArray()) {
        for (const auto& value : values.asArray()) {
            NamedExpression named;
            named.name = value.at("name").asString();
            named.text = value.at("text").asString();
            if (named.name.empty() || named.text.empty()) {
                return std::string("scanner definition values require name and text");
            }
            definition.values.push_back(std::move(named));
        }
    }

    const Json& score = root.contains("score") ? root.at("score") : root.at("score_components");
    if (score.isObject()) {
        for (const auto& [name, value] : score.asObject()) {
            ScoreComponent component;
            component.name = name;
            if (value.isString()) {
                component.text = value.asString();
            } else {
                component.text = value.at("text").asString();
                component.weight = value.at("weight").asDouble(1.0);
            }
            if (!component.text.empty()) definition.scoreComponents.push_back(std::move(component));
        }
    } else if (score.isArray()) {
        for (const auto& value : score.asArray()) {
            ScoreComponent component;
            component.name = value.at("name").asString();
            component.text = value.at("text").asString();
            component.weight = value.at("weight").asDouble(1.0);
            if (component.name.empty() || component.text.empty()) {
                return std::string("scanner definition score components require name and text");
            }
            definition.scoreComponents.push_back(std::move(component));
        }
    }

    if (definition.name.empty()) definition.name = "scanner";

    IndicatorEngine localEngine;
    const IndicatorEngine& engine = indicators ? *indicators : localEngine;
    auto compiled = definition.compile(config, engine);
    if (!compiled) return compiled.error();
    return definition;
}

std::string ScannerDefinition::toJson() const
{
    Json::Object root;
    root["name"] = Json(name);
    if (!universe.empty()) root["universe"] = Json(universe);
    const std::string filterValue = !filterText.empty() ? filterText : filter.text();
    if (!filterValue.empty()) root["filter"] = Json(filterValue);
    const std::string rankValue = !rankByText.empty() ? rankByText : rankBy.text();
    if (!rankValue.empty()) root["rank_by"] = Json(rankValue);
    root["rank_ascending"] = Json(rankAscending);
    root["limit"] = Json(static_cast<double>(limit));
    root["include_values"] = Json(includeValues);

    Json::Object valuesJson;
    for (const NamedExpression& value : values) {
        const std::string text = !value.text.empty() ? value.text : value.expression.text();
        if (!text.empty()) valuesJson[value.name] = Json(text);
    }
    root["values"] = Json(std::move(valuesJson));

    Json::Object scoreJson;
    for (const ScoreComponent& component : scoreComponents) {
        Json::Object entry;
        const std::string text = !component.text.empty() ? component.text : component.expression.text();
        entry["text"] = Json(text);
        entry["weight"] = Json(component.weight);
        scoreJson[component.name] = Json(std::move(entry));
    }
    root["score"] = Json(std::move(scoreJson));
    return Json(std::move(root)).dump(2);
}

Result<void> ScannerDefinition::compile(const ScannerConfig& config,
                                         const IndicatorEngine& indicators)
{
    CompileOptions options;
    options.config = &config;
    options.indicators = &indicators;

    if (!filterText.empty()) {
        auto compiled = compileExpression(filterText, options);
        if (!compiled) return std::string("filter: " + compiled.error());
        filter = std::move(compiled.value());
    }
    if (!rankByText.empty()) {
        auto compiled = compileExpression(rankByText, options);
        if (!compiled) return std::string("rank: " + compiled.error());
        rankBy = std::move(compiled.value());
    }
    for (NamedExpression& value : values) {
        if (value.text.empty()) {
            if (value.expression.empty()) return std::string("value '" + value.name + "' has no expression");
            continue;
        }
        auto compiled = compileExpression(value.text, options);
        if (!compiled) return std::string("value '" + value.name + "': " + compiled.error());
        value.expression = std::move(compiled.value());
    }
    for (ScoreComponent& component : scoreComponents) {
        if (component.text.empty()) {
            if (component.expression.empty()) {
                return std::string("score component '" + component.name + "' has no expression");
            }
            continue;
        }
        auto compiled = compileExpression(component.text, options);
        if (!compiled) return std::string("score component '" + component.name + "': " + compiled.error());
        component.expression = std::move(compiled.value());
    }
    return ok();
}

// ---------------------------------------------------------------------------
// Scanner
// ---------------------------------------------------------------------------

struct Scanner::Impl {
    explicit Impl(ScannerConfig value) : config(std::move(value))
    {
        if (config.chunkSize == 0) config.chunkSize = 256;
        pool = std::make_unique<detail::ThreadPool>(config.threadCount);
    }

    [[nodiscard]] Result<ScannerResult> run(const ScannerDefinition& definition,
                                            const Universe& universe,
                                            const MarketDataView& market,
                                            const FundamentalStore* fundamentals,
                                            const OptionsData* options,
                                            const RunOptions& runOptions);

    ScannerConfig config;
    IndicatorEngine indicators;
    std::unique_ptr<detail::ThreadPool> pool;
};

namespace {

std::uint64_t elapsedNs(Clock::time_point start)
{
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count());
}

std::size_t minimumLimit(std::size_t a, std::size_t b)
{
    if (a == 0) return b;
    if (b == 0) return a;
    return std::min(a, b);
}

} // namespace

Result<ScannerResult> Scanner::Impl::run(const ScannerDefinition& definition,
                                         const Universe& universe,
                                         const MarketDataView& market,
                                         const FundamentalStore* fundamentals,
                                         const OptionsData* options,
                                         const RunOptions& runOptions)
{
    const Clock::time_point start = Clock::now();
    ScannerResult result;
    ScanStats& stats = result.stats;

    // C++ callable path: if cppFilter is set it overrides the text filter entirely.
    const bool hasCppFilter = static_cast<bool>(definition.cppFilter);
    const bool hasCppRank   = static_cast<bool>(definition.cppRankBy);

    if (!hasCppFilter) {
        if (!definition.filterText.empty() && definition.filter.empty()) {
            return std::string("scanner filter is not compiled");
        }
        if (!definition.rankByText.empty() && definition.rankBy.empty()) {
            return std::string("scanner rank expression is not compiled");
        }
        for (const NamedExpression& value : definition.values) {
            if (!value.text.empty() && value.expression.empty()) {
                return std::string("scanner value '" + value.name + "' is not compiled");
            }
        }
        for (const ScoreComponent& component : definition.scoreComponents) {
            if (!component.text.empty() && component.expression.empty()) {
                return std::string("scanner score component '" + component.name + "' is not compiled");
            }
        }
    }

    const bool parallel = config.parallel && runOptions.parallel;
    detail::ThreadPool* poolPtr = parallel ? pool.get() : nullptr;
    stats.threads = poolPtr ? poolPtr->size() : 1;
    stats.universeSize = universe.size();

    std::vector<InstrumentId> ids;
    ids.reserve(universe.size());
    for (InstrumentId id : universe.ids()) {
        if (id >= market.size()) continue;
        if (!market.meetsWarmup(id, config.primaryTimeframe)) continue;
        ids.push_back(id);
    }

    TimestampNs timestamp = market.asOf();
    if (timestamp == kNoTimestamp) {
        for (InstrumentId id : ids) {
            timestamp = std::max(timestamp, market.snapshot(id).timestamp);
        }
    }
    result.timestamp = timestamp;

    if (ids.empty()) {
        stats.totalNs = elapsedNs(start);
        return result;
    }

    const Clock::time_point prepareStart = Clock::now();
    detail::PrepareInput prepareInput;
    prepareInput.market = &market;
    prepareInput.fundamentals = fundamentals;
    prepareInput.options = options;
    prepareInput.asOf = market.asOf();

    std::unordered_map<const ExpressionProgram*, detail::PreparedProgram> prepared;
    auto ensurePrepared = [&](const CompiledExpression& expression) -> Result<void> {
        if (expression.empty()) return ok();
        const ExpressionProgram* program = expression.program();
        if (prepared.find(program) != prepared.end()) return ok();
        detail::PreparedProgram programData;
        auto status = detail::prepareProgram(*program, prepareInput, indicators, poolPtr,
                                             config.chunkSize, ids, programData);
        if (!status) return status;
        result.diagnostics.insert(result.diagnostics.end(), programData.diagnostics.begin(),
                                  programData.diagnostics.end());
        prepared.emplace(program, std::move(programData));
        return ok();
    };

    if (!definition.filter.empty()) {
        auto status = ensurePrepared(definition.filter);
        if (!status) return status.error();
    }
    for (const NamedExpression& value : definition.values) {
        auto status = ensurePrepared(value.expression);
        if (!status) return status.error();
    }
    auto status = ensurePrepared(definition.rankBy);
    if (!status) return status.error();
    for (const ScoreComponent& component : definition.scoreComponents) {
        status = ensurePrepared(component.expression);
        if (!status) return status.error();
    }

    for (const auto& [program, programData] : prepared) {
        (void)program;
        stats.indicatorColumns += programData.data.indicators.size();
        stats.fundamentalColumns += programData.data.fundamentals.size();
        stats.optionColumns += programData.data.options.size();
        stats.crossSectionalColumns += programData.data.crossResults.size();
    }
    stats.prepareNs = elapsedNs(prepareStart);

    const detail::PreparedProgram* filterData =
        definition.filter.empty() ? nullptr : &prepared.at(definition.filter.program());
    std::vector<const detail::PreparedProgram*> valueData;
    valueData.reserve(definition.values.size());
    for (const NamedExpression& value : definition.values) {
        valueData.push_back(value.expression.empty() ? nullptr : &prepared.at(value.expression.program()));
    }
    const detail::PreparedProgram* rankData =
        definition.rankBy.empty() ? nullptr : &prepared.at(definition.rankBy.program());
    std::vector<const detail::PreparedProgram*> scoreData;
    scoreData.reserve(definition.scoreComponents.size());
    for (const ScoreComponent& component : definition.scoreComponents) {
        scoreData.push_back(component.expression.empty() ? nullptr
                                                         : &prepared.at(component.expression.program()));
    }

    const std::size_t count = ids.size();
    std::vector<InstrumentResult> rows(count);
    std::vector<std::vector<Value>> componentColumns(
        definition.scoreComponents.size(), std::vector<Value>(count, Value::missing()));

    std::atomic<bool> stop{false};
    std::atomic<bool> cancelled{false};
    std::atomic<bool> timedOut{false};
    const std::uint64_t maxMs = runOptions.maxExecutionMs != 0 ? runOptions.maxExecutionMs
                                                               : config.maxExecutionMs;
    const Clock::time_point evaluateStart = Clock::now();

    auto checkStop = [&]() -> bool {
        if (stop.load(std::memory_order_relaxed)) return true;
        if (runOptions.cancel && runOptions.cancel->load(std::memory_order_relaxed)) {
            cancelled.store(true, std::memory_order_relaxed);
            stop.store(true, std::memory_order_relaxed);
            return true;
        }
        if (maxMs != 0) {
            const std::uint64_t ms = static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count());
            if (ms >= maxMs) {
                timedOut.store(true, std::memory_order_relaxed);
                stop.store(true, std::memory_order_relaxed);
                return true;
            }
        }
        return false;
    };

    auto evaluateOne = [&](std::size_t index) {
        if (stop.load(std::memory_order_relaxed)) return;
        if ((index & 63) == 0 && checkStop()) return;

        const InstrumentId id = ids[index];
        InstrumentResult& row = rows[index];
        row.id = id;
        row.symbol = market.instrument(id).symbol;
        row.timestamp = market.asOf();

        try {
            std::vector<Value> stack;

            // ── filter ───────────────────────────────────────────────────────
            if (hasCppFilter) {
                // C++ callable path: no string parsing, direct lambda call.
                row.matched = definition.cppFilter(id, market, indicators);
                row.filterValue = Value::of(row.matched ? 1.0 : 0.0);
            } else if (filterData) {
                EvalContext context;
                context.market = &market;
                context.fundamentals = fundamentals;
                context.options = options;
                context.prepared = &filterData->data;
                context.asOf = market.asOf();
                row.filterValue = evaluateProgram(*definition.filter.program(), context, id, stack);
                row.matched = row.filterValue.valid && row.filterValue.number != 0.0;
            } else {
                row.matched = true;
            }

            // ── values ───────────────────────────────────────────────────────
            if (definition.includeValues && runOptions.includeValues) {
                // Text-compiled named values
                row.values.reserve(definition.values.size() + definition.cppValues.size());
                for (std::size_t i = 0; i < definition.values.size(); ++i) {
                    if (!valueData[i]) continue;
                    EvalContext context;
                    context.market = &market;
                    context.fundamentals = fundamentals;
                    context.options = options;
                    context.prepared = &valueData[i]->data;
                    context.asOf = market.asOf();
                    row.values.push_back(
                        ConditionValue{definition.values[i].name,
                                       evaluateProgram(*definition.values[i].expression.program(), context,
                                                       id, stack)});
                }
                // C++ callable named values (from ScannerBuilder::value())
                for (const CppValueEntry& entry : definition.cppValues) {
                    if (!entry.fn) continue;
                    const double v = entry.fn(id, market, indicators);
                    row.values.push_back(ConditionValue{entry.name, Value::of(v, std::isfinite(v))});
                }
            }

            // ── rank ─────────────────────────────────────────────────────────
            if (hasCppRank) {
                const double rv = definition.cppRankBy(id, market, indicators);
                row.rankValue = Value::of(rv, std::isfinite(rv));
            } else if (rankData) {
                EvalContext context;
                context.market = &market;
                context.fundamentals = fundamentals;
                context.options = options;
                context.prepared = &rankData->data;
                context.asOf = market.asOf();
                row.rankValue = evaluateProgram(*definition.rankBy.program(), context, id, stack);
            }

            // ── score components ──────────────────────────────────────────────
            for (std::size_t i = 0; i < definition.scoreComponents.size(); ++i) {
                if (!scoreData[i]) continue;
                EvalContext context;
                context.market = &market;
                context.fundamentals = fundamentals;
                context.options = options;
                context.prepared = &scoreData[i]->data;
                context.asOf = market.asOf();
                componentColumns[i][index] =
                    evaluateProgram(*definition.scoreComponents[i].expression.program(), context, id, stack);
            }
        } catch (const std::exception& exception) {
            row.error = exception.what();
            row.matched = false;
        } catch (...) {
            row.error = "unknown evaluation error";
            row.matched = false;
        }
    };

    if (poolPtr) {
        poolPtr->parallelFor(0, count, config.chunkSize, evaluateOne);
    } else {
        for (std::size_t i = 0; i < count; ++i) evaluateOne(i);
    }

    stats.cancelled = cancelled.load(std::memory_order_relaxed);
    stats.timedOut = timedOut.load(std::memory_order_relaxed);

    // Drop instruments that were never reached after cancellation/timeout.
    std::vector<std::size_t> active;
    active.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        if (rows[i].id != kInvalidInstrument) active.push_back(i);
    }

    std::vector<InstrumentResult> evaluatedRows;
    evaluatedRows.reserve(active.size());
    std::vector<std::vector<Value>> evaluatedComponents(
        definition.scoreComponents.size(), std::vector<Value>(active.size(), Value::missing()));
    for (std::size_t i = 0; i < active.size(); ++i) {
        evaluatedRows.push_back(std::move(rows[active[i]]));
        for (std::size_t c = 0; c < componentColumns.size(); ++c) {
            evaluatedComponents[c][i] = componentColumns[c][active[i]];
        }
    }
    stats.evaluated = evaluatedRows.size();

    if (!definition.scoreComponents.empty()) {
        std::vector<ScoreTerm> terms;
        terms.reserve(definition.scoreComponents.size());
        for (std::size_t i = 0; i < definition.scoreComponents.size(); ++i) {
            terms.push_back(ScoreTerm{definition.scoreComponents[i].weight, evaluatedComponents[i]});
        }
        auto scores = compositeScore(terms, true, false);
        if (!scores) return scores.error();
        for (std::size_t i = 0; i < evaluatedRows.size(); ++i) {
            evaluatedRows[i].score = scores.value()[i];
        }
    }
    stats.evaluateNs = elapsedNs(evaluateStart);

    for (const InstrumentResult& row : evaluatedRows) {
        if (row.matched) ++stats.matched;
    }

    const Clock::time_point rankStart = Clock::now();
    std::vector<std::size_t> order;
    order.reserve(evaluatedRows.size());
    for (std::size_t i = 0; i < evaluatedRows.size(); ++i) {
        if (runOptions.returnAll || evaluatedRows[i].matched) order.push_back(i);
    }

    if (rankData || hasCppRank) {
        std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
            const InstrumentResult& left = evaluatedRows[a];
            const InstrumentResult& right = evaluatedRows[b];
            if (left.rankValue.valid != right.rankValue.valid) return left.rankValue.valid;
            if (left.rankValue.valid && right.rankValue.valid &&
                left.rankValue.number != right.rankValue.number) {
                return definition.rankAscending ? left.rankValue.number < right.rankValue.number
                                                : left.rankValue.number > right.rankValue.number;
            }
            return left.id < right.id;
        });
    } else if (!definition.scoreComponents.empty()) {
        std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
            const InstrumentResult& left = evaluatedRows[a];
            const InstrumentResult& right = evaluatedRows[b];
            if (left.score.valid != right.score.valid) return left.score.valid;
            if (left.score.valid && right.score.valid && left.score.number != right.score.number) {
                return left.score.number > right.score.number;
            }
            return left.id < right.id;
        });
    }

    std::size_t limit = minimumLimit(definition.limit, runOptions.maxResults);
    limit = minimumLimit(limit, config.maxResults);
    if (limit != 0 && order.size() > limit) order.resize(limit);

    result.rows.reserve(order.size());
    for (std::size_t i = 0; i < order.size(); ++i) {
        InstrumentResult& row = evaluatedRows[order[i]];
        row.rank = i + 1;
        result.rows.push_back(std::move(row));
    }
    stats.returned = result.rows.size();
    stats.rankNs = elapsedNs(rankStart);
    stats.totalNs = elapsedNs(start);
    return result;
}

Scanner::Scanner(ScannerConfig config)
    : m_impl(std::make_unique<Impl>(std::move(config)))
{
}

Scanner::~Scanner() = default;

Scanner::Scanner(Scanner&&) noexcept = default;
Scanner& Scanner::operator=(Scanner&&) noexcept = default;

const ScannerConfig& Scanner::config() const noexcept
{
    return m_impl->config;
}

ScannerConfig& Scanner::config() noexcept
{
    return m_impl->config;
}

IndicatorEngine& Scanner::indicators() noexcept
{
    return m_impl->indicators;
}

const IndicatorEngine& Scanner::indicators() const noexcept
{
    return m_impl->indicators;
}

Result<CompiledExpression> Scanner::compile(std::string_view expression) const
{
    CompileOptions options;
    options.config = &m_impl->config;
    options.indicators = &m_impl->indicators;
    return compileExpression(expression, options);
}

Result<Universe> Scanner::resolveUniverse(const ScannerDefinition& definition,
                                          const UniverseManager& manager,
                                          const MarketDataStore& market,
                                          const FundamentalStore* fundamentals,
                                          const OptionsData* options)
{
    std::string name = definition.universe;
    if (name.empty()) name = m_impl->config.defaultUniverse;

    UniverseManager local;
    const UniverseManager* source = &manager;
    if (!name.empty() && !manager.has(name)) {
        for (const UniverseConfig& universe : m_impl->config.universes) {
            local.define(universe.name, universe.symbols, universe.base, universe.include,
                         universe.exclude, universe.filter);
        }
        if (local.has(name)) source = &local;
    }

    if (!name.empty() && source->has(name)) {
        UniverseResolution resolution = source->resolve(name, market);
        Universe universe = std::move(resolution.universe);
        const std::string& filterText = source->filter(name);
        if (!filterText.empty()) {
            ScannerDefinition filterDefinition;
            filterDefinition.filterText = filterText;
            auto compiled = filterDefinition.compile(m_impl->config, m_impl->indicators);
            if (!compiled) return std::string("universe filter: " + compiled.error());

            MarketDataView view(market, kNoTimestamp, m_impl->config.warmupBars,
                                m_impl->config.primaryTimeframe);
            RunOptions runOptions;
            runOptions.returnAll = false;
            runOptions.parallel = m_impl->config.parallel;
            auto scanned = m_impl->run(filterDefinition, universe, view, fundamentals, options, runOptions);
            if (!scanned) return scanned.error();
            Universe filtered(name, {});
            for (const InstrumentResult& row : scanned.value().rows) {
                if (row.matched) filtered.add(row.id);
            }
            return filtered;
        }
        return universe;
    }

    std::vector<InstrumentId> ids;
    ids.reserve(market.size());
    for (std::size_t i = 0; i < market.size(); ++i) {
        ids.push_back(static_cast<InstrumentId>(i));
    }
    return Universe(name.empty() ? "ALL" : name, std::move(ids));
}

Result<ScannerResult> Scanner::run(const ScannerDefinition& definition,
                                   const Universe& universe,
                                   const MarketDataStore& market,
                                   const FundamentalStore* fundamentals,
                                   const OptionsData* options,
                                   const RunOptions& runOptions)
{
    const std::size_t warmup = runOptions.warmupBars != 0 ? runOptions.warmupBars
                                                          : m_impl->config.warmupBars;
    MarketDataView view(market, runOptions.asOf, warmup, m_impl->config.primaryTimeframe);
    return m_impl->run(definition, universe, view, fundamentals, options, runOptions);
}

Result<ScannerResult> Scanner::run(const ScannerDefinition& definition,
                                   const MarketDataView& market,
                                   const FundamentalStore* fundamentals,
                                   const OptionsData* options,
                                   const RunOptions& runOptions)
{
    std::vector<InstrumentId> ids;
    ids.reserve(market.size());
    for (std::size_t i = 0; i < market.size(); ++i) {
        ids.push_back(static_cast<InstrumentId>(i));
    }
    Universe universe("ALL", std::move(ids));
    return m_impl->run(definition, universe, market, fundamentals, options, runOptions);
}

Result<ScannerResult> Scanner::run(const ScannerDefinition& definition,
                                   const Universe& universe,
                                   const MarketDataView& market,
                                   const FundamentalStore* fundamentals,
                                   const OptionsData* options,
                                   const RunOptions& runOptions)
{
    return m_impl->run(definition, universe, market, fundamentals, options, runOptions);
}

Result<ScannerResult> Scanner::run(const ScannerDefinition& definition,
                                   std::span<const std::string> symbols,
                                   const MarketDataStore& market,
                                   const FundamentalStore* fundamentals,
                                   const OptionsData* options,
                                   const RunOptions& runOptions)
{
    std::vector<InstrumentId> ids;
    ids.reserve(symbols.size());
    for (const std::string& symbol : symbols) {
        const InstrumentId id = market.findSymbol(symbol);
        if (id != kInvalidInstrument) ids.push_back(id);
    }
    Universe universe("SYMBOLS", std::move(ids));
    return run(definition, universe, market, fundamentals, options, runOptions);
}

} // namespace vc::scanner
