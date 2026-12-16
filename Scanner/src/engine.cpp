#include "internal/engine.h"

#include "venom/scanner/ranking.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <string>
#include <vector>

namespace vc::scanner::detail {
namespace {

std::vector<Value> makeColumn(std::size_t size)
{
    return std::vector<Value>(size, Value::missing());
}

void addDiagnostic(std::mutex& mutex, std::vector<std::string>& diagnostics, std::string message)
{
    std::lock_guard lock(mutex);
    if (diagnostics.size() < 32) diagnostics.push_back(std::move(message));
}

template <typename Fn>
void runRange(ThreadPool* pool, std::size_t count, std::size_t chunkSize, Fn&& fn)
{
    if (pool && pool->size() > 1) {
        pool->parallelFor(0, count, chunkSize, std::forward<Fn>(fn));
    } else {
        for (std::size_t i = 0; i < count; ++i) fn(i);
    }
}

} // namespace

Result<void> prepareProgram(const ExpressionProgram& program,
                            const PrepareInput& input,
                            const IndicatorEngine& indicators,
                            ThreadPool* pool,
                            std::size_t chunkSize,
                            std::span<const InstrumentId> ids,
                            PreparedProgram& out)
{
    if (!input.market) {
        return std::string("prepareProgram requires a market view");
    }
    if (chunkSize == 0) chunkSize = 256;

    const std::size_t marketSize = input.market->size();
    out.data.indicators.assign(program.indicators.size(), makeColumn(marketSize));
    out.data.fundamentals.assign(program.fundamentals.size(), makeColumn(marketSize));
    out.data.options.assign(program.options.size(), makeColumn(marketSize));
    out.data.crossResults.assign(program.crosses.size(), makeColumn(marketSize));
    out.diagnostics.clear();

    std::mutex diagnosticMutex;

    // Technical indicators -------------------------------------------------
    for (std::size_t requestIndex = 0; requestIndex < program.indicators.size(); ++requestIndex) {
        const IndicatorRequest& request = program.indicators[requestIndex];
        std::vector<Value>& column = out.data.indicators[requestIndex];
        const std::string name = request.name;
        const PriceSource source = request.source;
        const Timeframe timeframe = request.timeframe;
        const int offset = request.offset;

        runRange(pool, ids.size(), chunkSize, [&](std::size_t index) {
            const InstrumentId id = ids[index];
            if (id >= column.size()) return;
            if (!input.market->meetsWarmup(id, timeframe)) return;
            const auto candles = input.market->visibleSeries(id, timeframe);
            if (candles.empty()) return;
            auto result = indicators.compute(name, candles, request.params, source);
            if (!result) {
                addDiagnostic(diagnosticMutex, out.diagnostics,
                              "indicator " + name + ": " + result.error());
                return;
            }
            const auto& values = result.value();
            if (offset < 0 || static_cast<std::size_t>(offset) >= values.size()) return;
            const double value = values[values.size() - 1 - static_cast<std::size_t>(offset)];
            if (std::isfinite(value)) column[id] = Value::of(value);
        });
    }

    // Fundamentals ---------------------------------------------------------
    if (input.fundamentals) {
        for (std::size_t requestIndex = 0; requestIndex < program.fundamentals.size(); ++requestIndex) {
            const FundamentalRequest& request = program.fundamentals[requestIndex];
            std::vector<Value>& column = out.data.fundamentals[requestIndex];
            const std::string metric = request.metric;

            runRange(pool, ids.size(), chunkSize, [&](std::size_t index) {
                const InstrumentId id = ids[index];
                if (id >= column.size()) return;
                Value price = input.market->marketValue(id, MarketField::Last);
                if (!price.valid) price = input.market->marketValue(id, MarketField::Close);
                column[id] = FundamentalEngine::value(*input.fundamentals, id, metric, input.asOf,
                                                      price.valid ? price.number : kNaN);
            });
        }
    }

    // Options --------------------------------------------------------------
    if (input.options) {
        for (std::size_t requestIndex = 0; requestIndex < program.options.size(); ++requestIndex) {
            const OptionRequest& request = program.options[requestIndex];
            std::vector<Value>& column = out.data.options[requestIndex];
            const OptionField field = request.field;

            runRange(pool, ids.size(), chunkSize, [&](std::size_t index) {
                const InstrumentId id = ids[index];
                if (id >= column.size()) return;
                column[id] = input.options->value(id, field, input.asOf);
            });
        }
    }

    // Cross-sectional results ---------------------------------------------
    for (std::size_t crossIndex = 0; crossIndex < program.crosses.size(); ++crossIndex) {
        const CrossRequest& cross = program.crosses[crossIndex];
        if (!cross.operand) {
            return std::string("cross-sectional request has no operand");
        }

        PreparedProgram operand;
        auto prepared = prepareProgram(*cross.operand, input, indicators, pool, chunkSize, ids, operand);
        if (!prepared) return prepared.error();
        out.diagnostics.insert(out.diagnostics.end(), operand.diagnostics.begin(), operand.diagnostics.end());

        std::vector<Value> values(ids.size(), Value::missing());
        EvalContext context;
        context.market = input.market;
        context.fundamentals = input.fundamentals;
        context.options = input.options;
        context.prepared = &operand.data;
        context.asOf = input.asOf;

        runRange(pool, ids.size(), chunkSize, [&](std::size_t index) {
            thread_local std::vector<Value> stack;
            values[index] = evaluateProgram(*cross.operand, context, ids[index], stack);
        });

        RankOptions options;
        options.ascending = false;
        options.limit = 0;
        options.computePercentile = true;
        options.computeZScore = true;
        options.minimumSampleSize = 1;
        auto ranked = rankValues(ids, values, options);
        if (!ranked) return ranked.error();

        std::vector<Value>& column = out.data.crossResults[crossIndex];
        for (const RankedInstrument& item : ranked.value()) {
            if (!item.valid || item.id >= column.size()) continue;
            double value = kNaN;
            switch (cross.kind) {
            case CrossKind::Rank: value = static_cast<double>(item.rank); break;
            case CrossKind::Percentile: value = item.percentile; break;
            case CrossKind::ZScore: value = item.zscore; break;
            }
            if (std::isfinite(value)) column[item.id] = Value::of(value);
        }
    }

    return ok();
}

} // namespace vc::scanner::detail
