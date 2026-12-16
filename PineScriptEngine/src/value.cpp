#include "pine/value.hpp"

#include <algorithm>
#include <cstdlib>
#include <iomanip>
#include <limits>
#include <sstream>

namespace pine {

Value Value::boolean(bool v) {
    Value out;
    out.type_ = Type::Boolean;
    out.bool_ = v;
    return out;
}

Value Value::number(double v) {
    Value out;
    out.type_ = Type::Number;
    out.number_ = v;
    return out;
}

Value Value::string(std::string v) {
    Value out;
    out.type_ = Type::String;
    out.string_ = std::move(v);
    return out;
}

Value Value::color(std::string v) {
    Value out;
    out.type_ = Type::Color;
    out.string_ = std::move(v);
    return out;
}

Value Value::array(std::shared_ptr<ArrayValue> v) {
    Value out;
    out.type_ = Type::Array;
    out.array_ = std::move(v);
    return out;
}

Value Value::object(std::shared_ptr<ObjectValue> v) {
    Value out;
    out.type_ = Type::Object;
    out.object_ = std::move(v);
    return out;
}

Value Value::makeArray(std::vector<Value> items, bool tuple) {
    auto a = std::make_shared<ArrayValue>();
    a->items = std::move(items);
    a->tuple = tuple;
    return array(std::move(a));
}

bool Value::isTuple() const { return type_ == Type::Array && array_ && array_->tuple; }

bool Value::asBool() const {
    switch (type_) {
        case Type::Boolean: return bool_;
        case Type::Number: return number_ != 0.0 && !std::isnan(number_);
        case Type::String:
        case Type::Color: return !string_.empty();
        case Type::Array: return array_ && !array_->items.empty();
        case Type::Object: return object_ != nullptr;
        case Type::Na: return false;
    }
    return false;
}

double Value::asNumber() const {
    if (type_ == Type::Number) return number_;
    if (type_ == Type::Boolean) return bool_ ? 1.0 : 0.0;
    if (type_ == Type::String || type_ == Type::Color) {
        try {
            return std::stod(string_);
        } catch (...) {
            return std::numeric_limits<double>::quiet_NaN();
        }
    }
    return std::numeric_limits<double>::quiet_NaN();
}

const std::string& Value::asString() const {
    static const std::string empty;
    return (type_ == Type::String || type_ == Type::Color) ? string_ : empty;
}

std::shared_ptr<ArrayValue> Value::asArray() const {
    return type_ == Type::Array ? array_ : nullptr;
}

std::shared_ptr<ObjectValue> Value::asObject() const {
    return type_ == Type::Object ? object_ : nullptr;
}

bool Value::truthy() const { return asBool(); }

std::string Value::toString() const {
    switch (type_) {
        case Type::Na: return "na";
        case Type::Boolean: return bool_ ? "true" : "false";
        case Type::Number: {
            if (std::isnan(number_)) return "na";
            if (std::isinf(number_)) return number_ < 0 ? "-Infinity" : "Infinity";
            if (number_ == std::floor(number_) && std::fabs(number_) < 1e15) {
                std::ostringstream out;
                out << std::fixed << std::setprecision(0) << number_;
                return out.str();
            }
            std::ostringstream out;
            out << std::setprecision(12) << std::defaultfloat << number_;
            return out.str();
        }
        case Type::String:
        case Type::Color: return string_;
        case Type::Array: {
            std::string out = "[";
            if (array_) {
                for (std::size_t i = 0; i < array_->items.size(); ++i) {
                    if (i) out += ", ";
                    out += array_->items[i].toString();
                }
            }
            out += "]";
            return out;
        }
        case Type::Object: {
            if (!object_) return "na";
            std::string out = object_->typeName + "(";
            for (std::size_t i = 0; i < object_->fields.size(); ++i) {
                if (i) out += ", ";
                out += object_->fields[i].first + "=" + object_->fields[i].second.toString();
            }
            out += ")";
            return out;
        }
    }
    return "na";
}

bool Value::equals(const Value& other) const {
    if (type_ == Type::Na || other.type_ == Type::Na) return false;
    if (type_ != other.type_) return false;
    switch (type_) {
        case Type::Boolean: return bool_ == other.bool_;
        case Type::Number:
            if (std::isnan(number_) || std::isnan(other.number_)) return false;
            return number_ == other.number_;
        case Type::String:
        case Type::Color: return string_ == other.string_;
        case Type::Array: {
            if (array_ == other.array_) return true;
            if (!array_ || !other.array_) return false;
            if (array_->items.size() != other.array_->items.size()) return false;
            for (std::size_t i = 0; i < array_->items.size(); ++i) {
                if (!array_->items[i].equals(other.array_->items[i])) return false;
            }
            return true;
        }
        case Type::Object: return object_ == other.object_;
        case Type::Na: return false;
    }
    return false;
}

const char* Value::typeName() const {
    switch (type_) {
        case Type::Na: return "na";
        case Type::Boolean: return "bool";
        case Type::Number: return "float";
        case Type::String: return "string";
        case Type::Color: return "color";
        case Type::Array: return "array";
        case Type::Object: return "object";
    }
    return "na";
}

std::vector<Value>& Value::items() {
    static std::vector<Value> empty;
    return array_ ? array_->items : empty;
}

const std::vector<Value>& Value::items() const {
    static const std::vector<Value> empty;
    return array_ ? array_->items : empty;
}

double Value::numberOrNaN() const {
    if (type_ == Type::Number) return number_;
    return std::numeric_limits<double>::quiet_NaN();
}

Value* ObjectValue::find(std::string_view name) {
    for (auto& [key, value] : fields) {
        if (key == name) return &value;
    }
    return nullptr;
}

const Value* ObjectValue::find(std::string_view name) const {
    for (const auto& [key, value] : fields) {
        if (key == name) return &value;
    }
    return nullptr;
}

void ObjectValue::set(std::string name, Value value) {
    if (auto* existing = find(name)) {
        *existing = std::move(value);
        return;
    }
    fields.emplace_back(std::move(name), std::move(value));
}

Value numberFromDouble(double v) {
    if (std::isnan(v)) return Value::na();
    return Value::number(v);
}

Value binaryAdd(const Value& a, const Value& b) {
    if (a.isNa() || b.isNa()) return Value::na();
    if (a.isString() || b.isString() || a.isColor() || b.isColor()) {
        return Value::string(a.toString() + b.toString());
    }
    if (a.isNumber() && b.isNumber()) return numberFromDouble(a.asNumber() + b.asNumber());
    return Value::na();
}

Value binarySubtract(const Value& a, const Value& b) {
    if (!a.isNumber() || !b.isNumber()) return Value::na();
    return numberFromDouble(a.asNumber() - b.asNumber());
}

Value binaryMultiply(const Value& a, const Value& b) {
    if (!a.isNumber() || !b.isNumber()) return Value::na();
    return numberFromDouble(a.asNumber() * b.asNumber());
}

Value binaryDivide(const Value& a, const Value& b) {
    if (!a.isNumber() || !b.isNumber()) return Value::na();
    double d = b.asNumber();
    if (d == 0.0) return Value::na();
    return numberFromDouble(a.asNumber() / d);
}

Value binaryModulo(const Value& a, const Value& b) {
    if (!a.isNumber() || !b.isNumber()) return Value::na();
    double d = b.asNumber();
    if (d == 0.0) return Value::na();
    return numberFromDouble(std::fmod(a.asNumber(), d));
}

Value binaryCompare(const Value& a, const Value& b, std::string_view op) {
    if (a.isNa() || b.isNa()) return Value::na();
    bool result = false;
    if (a.isNumber() && b.isNumber()) {
        double x = a.asNumber();
        double y = b.asNumber();
        if (op == "<") result = x < y;
        else if (op == ">") result = x > y;
        else if (op == "<=") result = x <= y;
        else if (op == ">=") result = x >= y;
    } else if (a.isString() && b.isString()) {
        const auto& x = a.asString();
        const auto& y = b.asString();
        if (op == "<") result = x < y;
        else if (op == ">") result = x > y;
        else if (op == "<=") result = x <= y;
        else if (op == ">=") result = x >= y;
    } else {
        return Value::na();
    }
    return Value::boolean(result);
}

Value binaryEqual(const Value& a, const Value& b, bool negate) {
    if (a.isNa() || b.isNa()) return Value::boolean(false);
    return Value::boolean(a.equals(b) != negate);
}

Value unaryNegate(const Value& v) {
    if (!v.isNumber()) return Value::na();
    return numberFromDouble(-v.asNumber());
}

Value unaryPlus(const Value& v) {
    if (!v.isNumber()) return Value::na();
    return v;
}

Value unaryNot(const Value& v) {
    if (v.isNa()) return Value::na();
    return Value::boolean(!v.truthy());
}

}  // namespace pine
