#pragma once

#include <cmath>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pine {

struct Value;
using ArrayPtr = std::shared_ptr<std::vector<Value>>;

struct ArrayValue {
    std::vector<Value> items;
    bool tuple = false;
};

struct ObjectValue {
    std::string typeName;
    std::vector<std::pair<std::string, Value>> fields;

    [[nodiscard]] Value* find(std::string_view name);
    [[nodiscard]] const Value* find(std::string_view name) const;
    void set(std::string name, Value value);
};

class Value {
public:
    enum class Type { Na, Boolean, Number, String, Color, Array, Object };

    Value() = default;

    static Value na() { return Value(); }
    static Value boolean(bool v);
    static Value number(double v);
    static Value string(std::string v);
    static Value color(std::string v);
    static Value array(std::shared_ptr<ArrayValue> v);
    static Value object(std::shared_ptr<ObjectValue> v);
    static Value makeArray(std::vector<Value> items, bool tuple = false);
    static Value makeTuple(std::vector<Value> items) { return makeArray(std::move(items), true); }

    [[nodiscard]] Type type() const { return type_; }
    [[nodiscard]] bool isNa() const { return type_ == Type::Na; }
    [[nodiscard]] bool isBool() const { return type_ == Type::Boolean; }
    [[nodiscard]] bool isNumber() const { return type_ == Type::Number; }
    [[nodiscard]] bool isString() const { return type_ == Type::String; }
    [[nodiscard]] bool isColor() const { return type_ == Type::Color; }
    [[nodiscard]] bool isArray() const { return type_ == Type::Array; }
    [[nodiscard]] bool isTuple() const;
    [[nodiscard]] bool isObject() const { return type_ == Type::Object; }

    [[nodiscard]] bool asBool() const;
    [[nodiscard]] double asNumber() const;
    [[nodiscard]] const std::string& asString() const;
    [[nodiscard]] std::shared_ptr<ArrayValue> asArray() const;
    [[nodiscard]] std::shared_ptr<ObjectValue> asObject() const;

    [[nodiscard]] bool truthy() const;
    [[nodiscard]] std::string toString() const;

    [[nodiscard]] bool equals(const Value& other) const;
    [[nodiscard]] const char* typeName() const;

    [[nodiscard]] std::vector<Value>& items();
    [[nodiscard]] const std::vector<Value>& items() const;

    // Numeric helpers. They return NaN for non-numeric values.
    [[nodiscard]] double numberOrNaN() const;

private:
    Type type_ = Type::Na;
    bool bool_ = false;
    double number_ = 0.0;
    std::string string_;
    std::shared_ptr<ArrayValue> array_;
    std::shared_ptr<ObjectValue> object_;
};

[[nodiscard]] Value binaryAdd(const Value& a, const Value& b);
[[nodiscard]] Value binarySubtract(const Value& a, const Value& b);
[[nodiscard]] Value binaryMultiply(const Value& a, const Value& b);
[[nodiscard]] Value binaryDivide(const Value& a, const Value& b);
[[nodiscard]] Value binaryModulo(const Value& a, const Value& b);
[[nodiscard]] Value binaryCompare(const Value& a, const Value& b, std::string_view op);
[[nodiscard]] Value binaryEqual(const Value& a, const Value& b, bool negate);
[[nodiscard]] Value unaryNegate(const Value& v);
[[nodiscard]] Value unaryNot(const Value& v);
[[nodiscard]] Value unaryPlus(const Value& v);

[[nodiscard]] Value numberFromDouble(double v);

}  // namespace pine
