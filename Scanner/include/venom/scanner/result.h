#pragma once

#include <string>
#include <utility>

namespace vc::scanner {

// Small result type used throughout the public API. It deliberately avoids
// exceptions in hot paths and keeps error messages at the call site.
template <typename T>
class Result {
public:
    Result(T value) : m_value(std::move(value)), m_ok(true) {}
    Result(std::string error) : m_error(std::move(error)), m_ok(false) {}

    [[nodiscard]] bool hasValue() const noexcept { return m_ok; }
    [[nodiscard]] explicit operator bool() const noexcept { return m_ok; }

    [[nodiscard]] T& value() & { return m_value; }
    [[nodiscard]] const T& value() const& { return m_value; }
    [[nodiscard]] T&& value() && { return std::move(m_value); }

    [[nodiscard]] T valueOr(T fallback) const { return m_ok ? m_value : std::move(fallback); }
    [[nodiscard]] const std::string& error() const noexcept { return m_error; }

private:
    T m_value{};
    std::string m_error;
    bool m_ok = false;
};

template <>
class Result<void> {
public:
    Result() : m_ok(true) {}
    Result(std::string error) : m_error(std::move(error)), m_ok(false) {}

    [[nodiscard]] bool hasValue() const noexcept { return m_ok; }
    [[nodiscard]] explicit operator bool() const noexcept { return m_ok; }
    [[nodiscard]] const std::string& error() const noexcept { return m_error; }

private:
    std::string m_error;
    bool m_ok = false;
};

inline Result<void> ok() { return Result<void>{}; }
inline Result<void> fail(std::string error) { return Result<void>{std::move(error)}; }

} // namespace vc::scanner
