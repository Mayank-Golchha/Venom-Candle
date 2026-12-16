#include "venom/scanner/serialize.h"

#include "internal/json.h"

#include <cmath>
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

const char* eventTypeName(EventType type)
{
    switch (type) {
    case EventType::Enter: return "enter";
    case EventType::Exit: return "exit";
    case EventType::Level: return "level";
    case EventType::Update: return "update";
    }
    return "update";
}

Json statsJson(const ScanStats& stats)
{
    Json::Object out;
    out["universe_size"] = Json(static_cast<double>(stats.universeSize));
    out["evaluated"] = Json(static_cast<double>(stats.evaluated));
    out["matched"] = Json(static_cast<double>(stats.matched));
    out["returned"] = Json(static_cast<double>(stats.returned));
    out["threads"] = Json(static_cast<double>(stats.threads));
    out["indicator_columns"] = Json(static_cast<double>(stats.indicatorColumns));
    out["fundamental_columns"] = Json(static_cast<double>(stats.fundamentalColumns));
    out["option_columns"] = Json(static_cast<double>(stats.optionColumns));
    out["cross_sectional_columns"] = Json(static_cast<double>(stats.crossSectionalColumns));
    out["prepare_ns"] = Json(std::to_string(stats.prepareNs));
    out["evaluate_ns"] = Json(std::to_string(stats.evaluateNs));
    out["rank_ns"] = Json(std::to_string(stats.rankNs));
    out["total_ns"] = Json(std::to_string(stats.totalNs));
    out["cancelled"] = Json(stats.cancelled);
    out["timed_out"] = Json(stats.timedOut);
    return Json(std::move(out));
}

} // namespace

std::string toJson(const ScannerResult& result)
{
    Json::Object root;
    root["timestamp"] = Json(std::to_string(result.timestamp));

    Json::Array rows;
    rows.reserve(result.rows.size());
    for (const InstrumentResult& row : result.rows) {
        Json::Object entry;
        entry["id"] = Json(static_cast<double>(row.id));
        entry["symbol"] = Json(row.symbol);
        entry["matched"] = Json(row.matched);
        entry["filter"] = valueJson(row.filterValue);
        entry["rank_value"] = valueJson(row.rankValue);
        entry["score"] = valueJson(row.score);
        entry["rank"] = Json(static_cast<double>(row.rank));
        entry["timestamp"] = Json(std::to_string(row.timestamp));
        if (!row.error.empty()) entry["error"] = Json(row.error);

        Json::Object values;
        for (const ConditionValue& value : row.values) {
            values[value.name] = valueJson(value.value);
        }
        entry["values"] = Json(std::move(values));
        rows.emplace_back(std::move(entry));
    }
    root["rows"] = Json(std::move(rows));
    root["stats"] = statsJson(result.stats);

    Json::Array diagnostics;
    diagnostics.reserve(result.diagnostics.size());
    for (const std::string& diagnostic : result.diagnostics) {
        diagnostics.emplace_back(diagnostic);
    }
    root["diagnostics"] = Json(std::move(diagnostics));
    return Json(std::move(root)).dump(2);
}

std::string toJson(const ScannerDefinition& definition)
{
    return definition.toJson();
}

std::string toJson(const ScannerConfig& config)
{
    return config.toJson();
}

std::string toJson(const std::vector<ScannerEvent>& events)
{
    Json::Array array;
    array.reserve(events.size());
    for (const ScannerEvent& event : events) {
        Json::Object entry;
        entry["id"] = Json(static_cast<double>(event.id));
        entry["symbol"] = Json(event.symbol);
        entry["type"] = Json(eventTypeName(event.type));
        entry["timestamp"] = Json(std::to_string(event.timestamp));
        entry["entry"] = valueJson(event.entryValue);
        entry["exit"] = valueJson(event.exitValue);
        entry["score"] = valueJson(event.score);
        entry["rule"] = Json(event.rule);
        if (!event.error.empty()) entry["error"] = Json(event.error);
        array.emplace_back(std::move(entry));
    }
    return Json(std::move(array)).dump(2);
}

Result<ScannerDefinition> scannerDefinitionFromJson(std::string_view json,
                                                      const ScannerConfig& config,
                                                      const IndicatorEngine* indicators)
{
    return ScannerDefinition::fromJson(json, config, indicators);
}

} // namespace vc::scanner
