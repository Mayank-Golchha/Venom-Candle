#include "venom/scanner/config.h"

#include "internal/json.h"

#include <cctype>
#include <cmath>
#include <fstream>
#include <sstream>

namespace vc::scanner {
namespace {

using detail::Json;

Timeframe parseTimeframe(std::string_view name, Timeframe fallback)
{
    std::string value(name);
    for (char& c : value) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (value == "tick") return Timeframe::Tick;
    if (value == "1s" || value == "second1" || value == "1sec") return Timeframe::Second1;
    if (value == "5s" || value == "second5" || value == "5sec") return Timeframe::Second5;
    if (value == "1m" || value == "minute1" || value == "1min") return Timeframe::Minute1;
    if (value == "5m" || value == "minute5" || value == "5min") return Timeframe::Minute5;
    if (value == "15m" || value == "minute15" || value == "15min") return Timeframe::Minute15;
    if (value == "1h" || value == "hour1" || value == "hour") return Timeframe::Hour1;
    if (value == "1d" || value == "day1" || value == "day" || value == "daily") return Timeframe::Day1;
    if (value == "1w" || value == "week1" || value == "week" || value == "weekly") return Timeframe::Week1;
    if (value == "1M" || value == "month1" || value == "month" || value == "monthly") return Timeframe::Month1;
    return fallback;
}

std::vector<std::string> stringArray(const Json& value)
{
    std::vector<std::string> out;
    for (const auto& item : value.asArray()) {
        if (item.isString()) out.push_back(item.asString());
    }
    return out;
}

UniverseConfig parseUniverse(const std::string& name, const Json& value)
{
    UniverseConfig universe;
    universe.name = name;
    if (value.isArray()) {
        universe.symbols = stringArray(value);
        return universe;
    }
    if (!value.isObject()) return universe;
    universe.symbols = stringArray(value.at("symbols"));
    universe.base = value.at("base").asString();
    universe.include = stringArray(value.at("include"));
    universe.exclude = stringArray(value.at("exclude"));
    universe.filter = value.at("filter").asString();
    return universe;
}

} // namespace

Result<ScannerConfig> ScannerConfig::loadFromFile(const std::string& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) return std::string("cannot open scanner config: " + path);
    std::ostringstream buffer;
    buffer << file.rdbuf();
    return fromJson(buffer.str());
}

Result<ScannerConfig> ScannerConfig::fromJson(std::string_view json)
{
    Json root;
    std::string error;
    if (!Json::parse(json, root, error)) {
        return std::string("scanner config JSON error: " + error);
    }
    if (!root.isObject()) return std::string("scanner config root must be an object");

    ScannerConfig config;
    const Json& scanner = root.contains("scanner") ? root.at("scanner") : root;
    if (scanner.isObject()) {
        config.threadCount = static_cast<std::size_t>(scanner.at("threads").asInt(0));
        if (scanner.contains("thread_count")) {
            config.threadCount = static_cast<std::size_t>(scanner.at("thread_count").asInt(0));
        }
        config.chunkSize = static_cast<std::size_t>(scanner.at("chunk_size").asInt(256));
        config.maxExecutionMs = static_cast<std::uint64_t>(scanner.at("max_execution_ms").asInt(0));
        config.maxResults = static_cast<std::size_t>(scanner.at("max_results").asInt(0));
        config.primaryTimeframe = parseTimeframe(scanner.at("primary_timeframe").asString("1d"),
                                                 Timeframe::Day1);
        config.includeValues = scanner.at("include_values").asBool(true);
        config.parallel = scanner.at("parallel").asBool(true);
        config.warmupBars = static_cast<std::size_t>(scanner.at("warmup_bars").asInt(0));
        config.defaultUniverse = scanner.at("default_universe").asString();
    }

    const Json& constants = root.at("constants");
    for (const auto& [key, value] : constants.asObject()) {
        if (value.isNumber()) config.constants[key] = value.asDouble();
    }

    const Json& universes = root.at("universes");
    if (universes.isObject()) {
        for (const auto& [name, value] : universes.asObject()) {
            config.universes.push_back(parseUniverse(name, value));
        }
    } else if (universes.isArray()) {
        for (const auto& value : universes.asArray()) {
            if (!value.isObject()) continue;
            std::string name = value.at("name").asString();
            if (name.empty()) continue;
            config.universes.push_back(parseUniverse(name, value));
        }
    }

    auto validation = config.validate();
    if (!validation) return validation.error();
    return config;
}

std::string ScannerConfig::toJson() const
{
    Json::Object root;
    Json::Object scanner;
    scanner["threads"] = Json(static_cast<double>(threadCount));
    scanner["chunk_size"] = Json(static_cast<double>(chunkSize));
    scanner["max_execution_ms"] = Json(static_cast<double>(maxExecutionMs));
    scanner["max_results"] = Json(static_cast<double>(maxResults));
    scanner["primary_timeframe"] = Json(std::string(timeframeName(primaryTimeframe)));
    scanner["include_values"] = Json(includeValues);
    scanner["parallel"] = Json(parallel);
    scanner["warmup_bars"] = Json(static_cast<double>(warmupBars));
    if (!defaultUniverse.empty()) scanner["default_universe"] = Json(defaultUniverse);
    root["version"] = Json(1);
    root["scanner"] = Json(std::move(scanner));

    Json::Object constantsJson;
    for (const auto& [key, value] : constants) {
        if (std::isfinite(value)) constantsJson[key] = Json(value);
    }
    root["constants"] = Json(std::move(constantsJson));

    Json::Object universesJson;
    for (const auto& universe : universes) {
        Json::Object entry;
        Json::Array symbols;
        for (const auto& symbol : universe.symbols) symbols.emplace_back(symbol);
        entry["symbols"] = Json(std::move(symbols));
        if (!universe.base.empty()) entry["base"] = Json(universe.base);
        if (!universe.include.empty()) {
            Json::Array include;
            for (const auto& symbol : universe.include) include.emplace_back(symbol);
            entry["include"] = Json(std::move(include));
        }
        if (!universe.exclude.empty()) {
            Json::Array exclude;
            for (const auto& symbol : universe.exclude) exclude.emplace_back(symbol);
            entry["exclude"] = Json(std::move(exclude));
        }
        if (!universe.filter.empty()) entry["filter"] = Json(universe.filter);
        universesJson[universe.name] = Json(std::move(entry));
    }
    root["universes"] = Json(std::move(universesJson));
    return Json(std::move(root)).dump(2);
}

bool ScannerConfig::hasConstant(std::string_view name) const
{
    return constants.find(std::string(name)) != constants.end();
}

double ScannerConfig::constant(std::string_view name, double fallback) const
{
    auto it = constants.find(std::string(name));
    return it == constants.end() ? fallback : it->second;
}

Result<void> ScannerConfig::validate() const
{
    if (chunkSize == 0) return std::string("scanner.chunk_size must be greater than zero");
    for (const auto& [key, value] : constants) {
        if (key.empty()) return std::string("scanner constant name must not be empty");
        if (!std::isfinite(value)) return std::string("scanner constant is not finite: " + key);
    }
    for (const auto& universe : universes) {
        if (universe.name.empty()) return std::string("universe name must not be empty");
        if (universe.name.find_first_of(" \t\n") != std::string::npos) {
            return std::string("universe name must not contain whitespace: " + universe.name);
        }
    }
    return ok();
}

} // namespace vc::scanner
