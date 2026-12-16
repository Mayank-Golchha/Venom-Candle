// Allocation-conscious JSON field helpers shared by broker REST decoders.
//
// These do not parse broker messages on their own and never define broker
// schemas; they only make optional/number/string extraction consistent.
#pragma once

#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "nlohmann/json.hpp"

namespace vc::brokers::common {

inline std::optional<double> optionalDouble(const nlohmann::json& object,
                                            std::string_view key) {
    if (!object.is_object()) return std::nullopt;
    const auto it = object.find(std::string(key));
    if (it == object.end() || it->is_null()) return std::nullopt;
    double value = 0.0;
    if (it->is_number()) value = it->get<double>();
    else if (it->is_string()) {
        try { value = std::stod(it->get<std::string>()); } catch (...) { return std::nullopt; }
    } else {
        return std::nullopt;
    }
    if (!std::isfinite(value)) return std::nullopt;
    return value;
}

inline std::optional<std::int64_t> optionalInteger(const nlohmann::json& object,
                                                   std::string_view key) {
    if (!object.is_object()) return std::nullopt;
    const auto it = object.find(std::string(key));
    if (it == object.end() || it->is_null()) return std::nullopt;
    if (it->is_number_integer()) return it->get<std::int64_t>();
    if (it->is_number_unsigned()) return static_cast<std::int64_t>(it->get<std::uint64_t>());
    if (it->is_number_float()) {
        const double value = it->get<double>();
        if (std::isfinite(value)) return static_cast<std::int64_t>(value);
        return std::nullopt;
    }
    if (it->is_string()) {
        try { return std::stoll(it->get<std::string>()); } catch (...) { return std::nullopt; }
    }
    return std::nullopt;
}

inline double number(const nlohmann::json& object, std::string_view key,
                     double fallback = 0.0) {
    const auto value = optionalDouble(object, key);
    return value ? *value : fallback;
}

inline std::string text(const nlohmann::json& object, std::string_view key,
                        std::string fallback = {}) {
    if (!object.is_object()) return fallback;
    const auto it = object.find(std::string(key));
    if (it == object.end() || it->is_null()) return fallback;
    if (it->is_string()) return it->get<std::string>();
    if (it->is_number()) return it->dump();
    if (it->is_boolean()) return it->get<bool>() ? "true" : "false";
    return fallback;
}

inline bool boolean(const nlohmann::json& object, std::string_view key,
                    bool fallback = false) {
    if (!object.is_object()) return fallback;
    const auto it = object.find(std::string(key));
    if (it == object.end() || it->is_null()) return fallback;
    if (it->is_boolean()) return it->get<bool>();
    if (it->is_number()) return it->get<double>() != 0.0;
    if (it->is_string()) {
        const std::string value = it->get<std::string>();
        return value == "true" || value == "1" || value == "SUCCESS";
    }
    return fallback;
}

} // namespace vc::brokers::common
