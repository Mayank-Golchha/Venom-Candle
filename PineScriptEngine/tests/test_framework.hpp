#pragma once

#include <cmath>
#include <exception>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace ptest {

struct Failure : std::exception {
    std::string message;
    explicit Failure(std::string m) : message(std::move(m)) {}
    [[nodiscard]] const char* what() const noexcept override { return message.c_str(); }
};

struct TestCase {
    std::string suite;
    std::string name;
    std::function<void()> fn;
};

inline std::vector<TestCase>& registry() {
    static std::vector<TestCase> tests;
    return tests;
}

struct Registrar {
    Registrar(std::string suite, std::string name, std::function<void()> fn) {
        registry().push_back({std::move(suite), std::move(name), std::move(fn)});
    }
};

inline int& assertionCount() {
    static int count = 0;
    return count;
}

inline std::string location(const char* file, int line) {
    std::ostringstream out;
    out << file << ':' << line;
    return out.str();
}

template <typename T>
std::string valueToString(const T& value) {
    std::ostringstream out;
    if constexpr (std::is_enum_v<T>) {
        out << static_cast<long long>(value);
    } else if constexpr (requires { out << value; }) {
        out << value;
    } else {
        out << "<unprintable>";
    }
    return out.str();
}

template <typename A, typename B>
void checkEq(const A& a, const B& b, const char* ea, const char* eb, const char* file, int line) {
    ++assertionCount();
    if (!(a == b)) {
        std::ostringstream out;
        out << "CHECK_EQ failed at " << location(file, line) << "\n  lhs: " << ea << " = "
            << valueToString(a) << "\n  rhs: " << eb << " = " << valueToString(b);
        throw Failure(out.str());
    }
}

inline void checkTrue(bool value, const char* expr, const char* file, int line) {
    ++assertionCount();
    if (!value) {
        throw Failure("CHECK failed at " + location(file, line) + "\n  expr: " + expr);
    }
}

inline void checkNear(double a, double b, double eps, const char* ea, const char* eb, const char* file,
                      int line) {
    ++assertionCount();
    if (std::fabs(a - b) > eps) {
        std::ostringstream out;
        out << "CHECK_NEAR failed at " << location(file, line) << "\n  " << ea << " = " << a
            << "\n  " << eb << " = " << b << "\n  tolerance: " << eps;
        throw Failure(out.str());
    }
}

int runAll(int argc, char** argv);

}  // namespace ptest

#define PINE_TEST(suite, name)                                                       \
    static void pine_test_##suite##_##name();                                        \
    static ::ptest::Registrar pine_registrar_##suite##_##name(                       \
        #suite, #name, &pine_test_##suite##_##name);                                 \
    static void pine_test_##suite##_##name()

#define CHECK(expr) ::ptest::checkTrue(static_cast<bool>(expr), #expr, __FILE__, __LINE__)
#define CHECK_FALSE(expr) ::ptest::checkTrue(!static_cast<bool>(expr), "!(" #expr ")", __FILE__, __LINE__)
#define CHECK_EQ(a, b) ::ptest::checkEq((a), (b), #a, #b, __FILE__, __LINE__)
#define CHECK_NE(a, b) ::ptest::checkTrue((a) != (b), #a " != " #b, __FILE__, __LINE__)
#define CHECK_NEAR(a, b, eps) ::ptest::checkNear((a), (b), (eps), #a, #b, __FILE__, __LINE__)
