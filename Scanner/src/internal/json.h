#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace vc::scanner::detail {

class Json {
public:
    using Array = std::vector<Json>;
    using Object = std::map<std::string, Json>;

    Json() = default;
    Json(std::nullptr_t) {}
    Json(bool value) : m_value(value) {}
    Json(double value) : m_value(value) {}
    Json(int value) : m_value(static_cast<double>(value)) {}
    Json(std::size_t value) : m_value(static_cast<double>(value)) {}
    Json(std::string value) : m_value(std::move(value)) {}
    Json(const char* value) : m_value(std::string(value)) {}
    Json(Array value) : m_value(std::move(value)) {}
    Json(Object value) : m_value(std::move(value)) {}

    [[nodiscard]] bool isNull() const noexcept { return std::holds_alternative<std::monostate>(m_value); }
    [[nodiscard]] bool isBool() const noexcept { return std::holds_alternative<bool>(m_value); }
    [[nodiscard]] bool isNumber() const noexcept { return std::holds_alternative<double>(m_value); }
    [[nodiscard]] bool isString() const noexcept { return std::holds_alternative<std::string>(m_value); }
    [[nodiscard]] bool isArray() const noexcept { return std::holds_alternative<Array>(m_value); }
    [[nodiscard]] bool isObject() const noexcept { return std::holds_alternative<Object>(m_value); }

    [[nodiscard]] bool asBool(bool fallback = false) const noexcept;
    [[nodiscard]] double asDouble(double fallback = 0.0) const noexcept;
    [[nodiscard]] std::int64_t asInt(std::int64_t fallback = 0) const noexcept;
    [[nodiscard]] std::string asString(std::string fallback = {}) const;
    [[nodiscard]] const Array& asArray() const;
    [[nodiscard]] const Object& asObject() const;

    [[nodiscard]] std::size_t size() const noexcept;
    [[nodiscard]] bool contains(std::string_view key) const;
    [[nodiscard]] const Json& at(std::string_view key) const;
    [[nodiscard]] const Json& at(std::size_t index) const;
    [[nodiscard]] const Json* find(std::string_view key) const;

    [[nodiscard]] std::string dump(int indent = -1) const;

    [[nodiscard]] static bool parse(std::string_view text, Json& out, std::string& error);

private:
    std::variant<std::monostate, bool, double, std::string, Array, Object> m_value;
};

} // namespace vc::scanner::detail
