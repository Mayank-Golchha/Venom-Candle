#include "pine/builtins.hpp"
#include "pine/time.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <limits>
#include <numeric>
#include <sstream>
#include <string>
#include <unordered_set>

namespace pine {
namespace {

using NamedArgs = std::unordered_map<std::string, Value>;

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

Value arg(const std::vector<Value>& pos, const NamedArgs& named, std::size_t index,
          const char* name, Value fallback = Value::na()) {
    auto it = named.find(name);
    if (it != named.end()) return it->second;
    if (index < pos.size()) return pos[index];
    return fallback;
}

double numberArg(const std::vector<Value>& pos, const NamedArgs& named, std::size_t index,
                 const char* name, double fallback = kNaN) {
    Value v = arg(pos, named, index, name);
    if (v.isNa()) return fallback;
    if (!v.isNumber()) return fallback;
    return v.asNumber();
}

int intArg(const std::vector<Value>& pos, const NamedArgs& named, std::size_t index,
           const char* name, int fallback) {
    double n = numberArg(pos, named, index, name, static_cast<double>(fallback));
    if (std::isnan(n)) return fallback;
    return static_cast<int>(n);
}

std::string stringArg(const std::vector<Value>& pos, const NamedArgs& named, std::size_t index,
                      const char* name, std::string fallback = {}) {
    Value v = arg(pos, named, index, name);
    if (v.isNa()) return fallback;
    return v.toString();
}

Value numberValue(double v) {
    if (std::isnan(v) || std::isinf(v)) return Value::na();
    return Value::number(v);
}

bool allNumbers(const std::deque<Value>& window) {
    for (const auto& v : window) {
        if (!v.isNumber()) return false;
    }
    return true;
}

double mean(const std::deque<Value>& window) {
    double sum = 0.0;
    for (const auto& v : window) sum += v.asNumber();
    return sum / static_cast<double>(window.size());
}

double populationVariance(const std::deque<Value>& window) {
    if (window.empty()) return kNaN;
    double avg = mean(window);
    double sum = 0.0;
    for (const auto& v : window) {
        double d = v.asNumber() - avg;
        sum += d * d;
    }
    return sum / static_cast<double>(window.size());
}

Value taSma(Engine& engine, const Expr& call, const std::vector<Value>& pos,
            const NamedArgs& named) {
    Value source = arg(pos, named, 0, "source");
    int length = intArg(pos, named, 1, "length", 14);
    if (length <= 0) return Value::na();
    CallState& st = engine.callState(call);
    st.window.push_back(source);
    while (static_cast<int>(st.window.size()) > length) st.window.pop_front();
    if (static_cast<int>(st.window.size()) < length || !allNumbers(st.window)) return Value::na();
    return numberValue(mean(st.window));
}

Value taEmaImpl(Engine& engine, const Expr& call, const std::vector<Value>& pos,
                const NamedArgs& named, bool rma) {
    Value source = arg(pos, named, 0, "source");
    int length = intArg(pos, named, 1, "length", 14);
    if (length <= 0) return Value::na();
    CallState& st = engine.callState(call, rma ? "rma" : "ema");
    if (source.isNa() || !source.isNumber()) return Value::na();

    st.window.push_back(source);
    while (static_cast<int>(st.window.size()) > length) st.window.pop_front();

    if (!st.b1) {
        if (static_cast<int>(st.window.size()) < length || !allNumbers(st.window)) {
            return Value::na();
        }
        st.d1 = mean(st.window);
        st.b1 = true;
        return numberValue(st.d1);
    }

    double alpha = rma ? 1.0 / static_cast<double>(length)
                       : 2.0 / static_cast<double>(length + 1);
    st.d1 = alpha * source.asNumber() + (1.0 - alpha) * st.d1;
    return numberValue(st.d1);
}

Value taWma(Engine& engine, const Expr& call, const std::vector<Value>& pos,
            const NamedArgs& named) {
    Value source = arg(pos, named, 0, "source");
    int length = intArg(pos, named, 1, "length", 14);
    if (length <= 0) return Value::na();
    CallState& st = engine.callState(call);
    st.window.push_back(source);
    while (static_cast<int>(st.window.size()) > length) st.window.pop_front();
    if (static_cast<int>(st.window.size()) < length || !allNumbers(st.window)) return Value::na();
    double weighted = 0.0;
    double weights = 0.0;
    int weight = 1;
    for (const auto& v : st.window) {
        weighted += v.asNumber() * weight;
        weights += weight;
        ++weight;
    }
    return numberValue(weighted / weights);
}

Value taRsi(Engine& engine, const Expr& call, const std::vector<Value>& pos,
            const NamedArgs& named) {
    Value source = arg(pos, named, 0, "source");
    int length = intArg(pos, named, 1, "length", 14);
    if (length <= 0 || source.isNa() || !source.isNumber()) return Value::na();
    CallState& st = engine.callState(call);

    if (!st.b1) {
        st.v1 = source;
        st.b1 = true;
        return Value::na();
    }
    if (st.v1.isNa() || !st.v1.isNumber()) {
        st.v1 = source;
        return Value::na();
    }

    double change = source.asNumber() - st.v1.asNumber();
    st.v1 = source;
    double gain = std::max(change, 0.0);
    double loss = std::max(-change, 0.0);

    ++st.i1;
    if (st.i1 < length) {
        st.d1 += gain;
        st.d2 += loss;
        return Value::na();
    }
    if (st.i1 == length) {
        st.d1 = (st.d1 + gain) / length;
        st.d2 = (st.d2 + loss) / length;
        st.b2 = true;
    } else {
        st.d1 = (st.d1 * (length - 1) + gain) / length;
        st.d2 = (st.d2 * (length - 1) + loss) / length;
    }

    if (st.d2 == 0.0) return Value::number(100.0);
    if (st.d1 == 0.0) return Value::number(0.0);
    double rs = st.d1 / st.d2;
    return numberValue(100.0 - 100.0 / (1.0 + rs));
}

Value taAtr(Engine& engine, const Expr& call, const std::vector<Value>& pos,
            const NamedArgs& named) {
    int length = intArg(pos, named, 0, "length", 14);
    if (length <= 0) return Value::na();
    const Bar& bar = engine.currentBar();
    CallState& st = engine.callState(call);

    double tr = bar.high - bar.low;
    if (st.b1 && st.v1.isNumber()) {
        double prevClose = st.v1.asNumber();
        tr = std::max(tr, std::fabs(bar.high - prevClose));
        tr = std::max(tr, std::fabs(bar.low - prevClose));
    }
    st.b1 = true;
    st.v1 = Value::number(bar.close);
    ++st.i1;

    if (st.i1 < length) {
        st.d1 += tr;
        return Value::na();
    }
    if (st.i1 == length) {
        st.d1 = (st.d1 + tr) / length;
        return numberValue(st.d1);
    }
    st.d1 = (st.d1 * (length - 1) + tr) / length;
    return numberValue(st.d1);
}

Value taCrossover(Engine& engine, const Expr& call, const std::vector<Value>& pos,
                  const NamedArgs& named, bool under) {
    Value a = arg(pos, named, 0, "source1");
    Value b = arg(pos, named, 1, "source2");
    CallState& st = engine.callState(call, under ? "crossunder" : "crossover");
    bool result = false;
    if (st.b1 && st.v1.isNumber() && st.v2.isNumber() && a.isNumber() && b.isNumber()) {
        double pa = st.v1.asNumber();
        double pb = st.v2.asNumber();
        if (under) {
            result = pa >= pb && a.asNumber() < b.asNumber();
        } else {
            result = pa <= pb && a.asNumber() > b.asNumber();
        }
    }
    st.v1 = a;
    st.v2 = b;
    st.b1 = true;
    return Value::boolean(result);
}

Value taChange(Engine& engine, const Expr& call, const std::vector<Value>& pos,
               const NamedArgs& named) {
    Value source = arg(pos, named, 0, "source");
    int length = intArg(pos, named, 1, "length", 1);
    if (length < 0) length = 0;
    CallState& st = engine.callState(call);
    st.window.push_back(source);
    while (static_cast<int>(st.window.size()) > length + 2) st.window.pop_front();
    if (static_cast<int>(st.window.size()) <= length) return Value::na();
    const Value& previous = st.window[st.window.size() - 1 - static_cast<std::size_t>(length)];
    if (!source.isNumber() || !previous.isNumber()) return Value::na();
    return numberValue(source.asNumber() - previous.asNumber());
}

Value taRoc(Engine& engine, const Expr& call, const std::vector<Value>& pos,
            const NamedArgs& named) {
    Value source = arg(pos, named, 0, "source");
    int length = intArg(pos, named, 1, "length", 9);
    if (length < 0) length = 0;
    CallState& st = engine.callState(call);
    st.window.push_back(source);
    while (static_cast<int>(st.window.size()) > length + 1) st.window.pop_front();
    if (static_cast<int>(st.window.size()) <= length) return Value::na();
    const Value& previous = st.window.front();
    if (!source.isNumber() || !previous.isNumber() || previous.asNumber() == 0.0) {
        return Value::na();
    }
    return numberValue((source.asNumber() - previous.asNumber()) / previous.asNumber() * 100.0);
}

Value taHighestLowest(Engine& engine, const Expr& call, const std::vector<Value>& pos,
                      const NamedArgs& named, bool highest) {
    Value source = arg(pos, named, 0, "source");
    int length = intArg(pos, named, 1, "length", 14);
    if (length <= 0) return Value::na();
    CallState& st = engine.callState(call, highest ? "highest" : "lowest");
    st.window.push_back(source);
    while (static_cast<int>(st.window.size()) > length) st.window.pop_front();
    if (static_cast<int>(st.window.size()) < length || !allNumbers(st.window)) return Value::na();
    double result = st.window.front().asNumber();
    for (const auto& v : st.window) {
        result = highest ? std::max(result, v.asNumber()) : std::min(result, v.asNumber());
    }
    return numberValue(result);
}

Value taStdev(Engine& engine, const Expr& call, const std::vector<Value>& pos,
              const NamedArgs& named, bool variance) {
    Value source = arg(pos, named, 0, "source");
    int length = intArg(pos, named, 1, "length", 14);
    if (length <= 0) return Value::na();
    CallState& st = engine.callState(call, variance ? "variance" : "stdev");
    st.window.push_back(source);
    while (static_cast<int>(st.window.size()) > length) st.window.pop_front();
    if (static_cast<int>(st.window.size()) < length || !allNumbers(st.window)) return Value::na();
    double var = populationVariance(st.window);
    return numberValue(variance ? var : std::sqrt(var));
}

Value taDev(Engine& engine, const Expr& call, const std::vector<Value>& pos,
            const NamedArgs& named) {
    Value source = arg(pos, named, 0, "source");
    int length = intArg(pos, named, 1, "length", 14);
    if (length <= 0) return Value::na();
    CallState& st = engine.callState(call);
    st.window.push_back(source);
    while (static_cast<int>(st.window.size()) > length) st.window.pop_front();
    if (static_cast<int>(st.window.size()) < length || !allNumbers(st.window)) return Value::na();
    double avg = mean(st.window);
    double sum = 0.0;
    for (const auto& v : st.window) sum += std::fabs(v.asNumber() - avg);
    return numberValue(sum / static_cast<double>(st.window.size()));
}

Value taCum(Engine& engine, const Expr& call, const std::vector<Value>& pos,
            const NamedArgs& named) {
    Value source = arg(pos, named, 0, "source");
    CallState& st = engine.callState(call);
    if (source.isNa() || !source.isNumber()) return Value::na();
    st.d1 += source.asNumber();
    return numberValue(st.d1);
}

Value taBarssince(Engine& engine, const Expr& call, const std::vector<Value>& pos,
                  const NamedArgs& named) {
    Value condition = arg(pos, named, 0, "condition");
    CallState& st = engine.callState(call);
    if (condition.truthy()) {
        st.i1 = 0;
        st.b1 = true;
        return Value::number(0.0);
    }
    if (!st.b1) return Value::na();
    ++st.i1;
    return Value::number(static_cast<double>(st.i1));
}

Value taValuewhen(Engine& engine, const Expr& call, const std::vector<Value>& pos,
                  const NamedArgs& named) {
    Value condition = arg(pos, named, 0, "condition");
    Value source = arg(pos, named, 1, "source");
    int occurrence = intArg(pos, named, 2, "occurrence", 0);
    CallState& st = engine.callState(call);
    if (condition.truthy()) st.history.push_back(source);
    if (occurrence < 0) return Value::na();
    if (static_cast<int>(st.history.size()) <= occurrence) return Value::na();
    return st.history[st.history.size() - 1 - static_cast<std::size_t>(occurrence)];
}

Value taTr(Engine& engine, const std::vector<Value>& pos, const NamedArgs& named) {
    const Bar& bar = engine.currentBar();
    double tr = bar.high - bar.low;
    if (engine.barIndex() > 0) {
        const Bar& prev = engine.bars()[static_cast<std::size_t>(engine.barIndex() - 1)];
        tr = std::max(tr, std::fabs(bar.high - prev.close));
        tr = std::max(tr, std::fabs(bar.low - prev.close));
    }
    (void)pos;
    (void)named;
    return numberValue(tr);
}

Value taMedian(Engine& engine, const Expr& call, const std::vector<Value>& pos,
               const NamedArgs& named) {
    Value source = arg(pos, named, 0, "source");
    int length = intArg(pos, named, 1, "length", 14);
    if (length <= 0) return Value::na();
    CallState& st = engine.callState(call);
    st.window.push_back(source);
    while (static_cast<int>(st.window.size()) > length) st.window.pop_front();
    if (static_cast<int>(st.window.size()) < length || !allNumbers(st.window)) return Value::na();
    std::vector<double> values;
    values.reserve(st.window.size());
    for (const auto& v : st.window) values.push_back(v.asNumber());
    std::sort(values.begin(), values.end());
    std::size_t mid = values.size() / 2;
    if (values.size() % 2 == 0) return numberValue((values[mid - 1] + values[mid]) / 2.0);
    return numberValue(values[mid]);
}

// ---- math --------------------------------------------------------------

Value mathUnary(const std::vector<Value>& pos, const NamedArgs& named, double (*fn)(double)) {
    Value v = arg(pos, named, 0, "number");
    if (!v.isNumber()) return Value::na();
    return numberValue(fn(v.asNumber()));
}

Value mathMinMax(const std::vector<Value>& pos, const NamedArgs& named, bool maximum) {
    if (pos.empty()) return Value::na();
    double result = maximum ? -std::numeric_limits<double>::infinity()
                            : std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i < pos.size(); ++i) {
        const char* name = i == 0 ? "number0" : (i == 1 ? "number1" : "number2");
        Value v = named.count(name) ? named.at(name) : pos[i];
        if (!v.isNumber()) return Value::na();
        result = maximum ? std::max(result, v.asNumber()) : std::min(result, v.asNumber());
    }
    for (const auto& [key, value] : named) {
        if (!value.isNumber()) return Value::na();
        result = maximum ? std::max(result, value.asNumber()) : std::min(result, value.asNumber());
    }
    return numberValue(result);
}

Value mathRound(const std::vector<Value>& pos, const NamedArgs& named) {
    Value v = arg(pos, named, 0, "number");
    if (!v.isNumber()) return Value::na();
    int precision = intArg(pos, named, 1, "precision", 0);
    double factor = std::pow(10.0, precision);
    return numberValue(std::round(v.asNumber() * factor) / factor);
}

Value mathSum(Engine& engine, const Expr& call, const std::vector<Value>& pos,
              const NamedArgs& named) {
    Value source = arg(pos, named, 0, "source");
    int length = intArg(pos, named, 1, "length", 14);
    if (length <= 0) return Value::na();
    CallState& st = engine.callState(call);
    st.window.push_back(source);
    while (static_cast<int>(st.window.size()) > length) st.window.pop_front();
    if (static_cast<int>(st.window.size()) < length || !allNumbers(st.window)) return Value::na();
    double sum = 0.0;
    for (const auto& v : st.window) sum += v.asNumber();
    return numberValue(sum);
}

// ---- arrays ------------------------------------------------------------

std::shared_ptr<ArrayValue> arrayFrom(const Value& v) { return v.asArray(); }

Value arrayNew(const std::vector<Value>& pos, const NamedArgs& named) {
    if (pos.empty() || pos[0].isNa()) {
        return Value::makeArray({});
    }
    if (!pos[0].isNumber()) return Value::makeArray({});
    int size = static_cast<int>(pos[0].asNumber());
    if (size <= 0) return Value::makeArray({});
    Value fill = pos.size() > 1 ? pos[1] : Value::na();
    std::vector<Value> items(static_cast<std::size_t>(size), fill);
    (void)named;
    return Value::makeArray(std::move(items));
}

Value arrayPush(const std::vector<Value>& pos) {
    if (pos.size() < 2) return Value::na();
    auto arr = arrayFrom(pos[0]);
    if (!arr) return Value::na();
    arr->items.push_back(pos[1]);
    return Value::na();
}

Value arrayPop(const std::vector<Value>& pos) {
    if (pos.empty()) return Value::na();
    auto arr = arrayFrom(pos[0]);
    if (!arr || arr->items.empty()) return Value::na();
    Value out = arr->items.back();
    arr->items.pop_back();
    return out;
}

Value arrayShift(const std::vector<Value>& pos) {
    if (pos.empty()) return Value::na();
    auto arr = arrayFrom(pos[0]);
    if (!arr || arr->items.empty()) return Value::na();
    Value out = arr->items.front();
    arr->items.erase(arr->items.begin());
    return out;
}

Value arrayGet(const std::vector<Value>& pos) {
    if (pos.size() < 2) return Value::na();
    auto arr = arrayFrom(pos[0]);
    if (!arr || !pos[1].isNumber()) return Value::na();
    auto i = static_cast<long long>(pos[1].asNumber());
    if (i < 0 || static_cast<std::size_t>(i) >= arr->items.size()) return Value::na();
    return arr->items[static_cast<std::size_t>(i)];
}

Value arraySet(const std::vector<Value>& pos) {
    if (pos.size() < 3) return Value::na();
    auto arr = arrayFrom(pos[0]);
    if (!arr || !pos[1].isNumber()) return Value::na();
    auto i = static_cast<long long>(pos[1].asNumber());
    if (i < 0 || static_cast<std::size_t>(i) >= arr->items.size()) return Value::na();
    arr->items[static_cast<std::size_t>(i)] = pos[2];
    return Value::na();
}

Value arrayInsert(const std::vector<Value>& pos) {
    if (pos.size() < 3) return Value::na();
    auto arr = arrayFrom(pos[0]);
    if (!arr || !pos[1].isNumber()) return Value::na();
    auto i = static_cast<long long>(pos[1].asNumber());
    if (i < 0 || static_cast<std::size_t>(i) > arr->items.size()) return Value::na();
    arr->items.insert(arr->items.begin() + i, pos[2]);
    return Value::na();
}

Value arrayRemove(const std::vector<Value>& pos) {
    if (pos.size() < 2) return Value::na();
    auto arr = arrayFrom(pos[0]);
    if (!arr || !pos[1].isNumber()) return Value::na();
    auto i = static_cast<long long>(pos[1].asNumber());
    if (i < 0 || static_cast<std::size_t>(i) >= arr->items.size()) return Value::na();
    Value out = arr->items[static_cast<std::size_t>(i)];
    arr->items.erase(arr->items.begin() + i);
    return out;
}

Value arrayClear(const std::vector<Value>& pos) {
    if (pos.empty()) return Value::na();
    auto arr = arrayFrom(pos[0]);
    if (arr) arr->items.clear();
    return Value::na();
}

Value arrayUnshift(const std::vector<Value>& pos) {
    if (pos.size() < 2) return Value::na();
    auto arr = arrayFrom(pos[0]);
    if (!arr) return Value::na();
    arr->items.insert(arr->items.begin(), pos[1]);
    return Value::na();
}

Value arrayIndexOf(const std::vector<Value>& pos, bool last) {
    if (pos.size() < 2) return Value::na();
    auto arr = arrayFrom(pos[0]);
    if (!arr) return Value::na();
    for (std::size_t k = 0; k < arr->items.size(); ++k) {
        std::size_t i = last ? arr->items.size() - 1 - k : k;
        if (arr->items[i].equals(pos[1])) return Value::number(static_cast<double>(i));
    }
    return Value::number(-1.0);
}

Value arrayIncludes(const std::vector<Value>& pos) {
    Value index = arrayIndexOf(pos, false);
    return Value::boolean(index.isNumber() && index.asNumber() >= 0);
}

Value arraySlice(const std::vector<Value>& pos) {
    if (pos.size() < 2 || !pos[1].isNumber()) return Value::na();
    auto arr = arrayFrom(pos[0]);
    if (!arr) return Value::na();
    long long from = static_cast<long long>(pos[1].asNumber());
    long long to = pos.size() > 2 && pos[2].isNumber()
                       ? static_cast<long long>(pos[2].asNumber())
                       : static_cast<long long>(arr->items.size());
    if (from < 0) from = 0;
    if (to > static_cast<long long>(arr->items.size())) to = static_cast<long long>(arr->items.size());
    if (from > to) return Value::makeArray({});
    return Value::makeArray(std::vector<Value>(arr->items.begin() + from, arr->items.begin() + to));
}

Value arrayAggregate(const std::vector<Value>& pos, const std::string& op) {
    if (pos.empty()) return Value::na();
    auto arr = arrayFrom(pos[0]);
    if (!arr || arr->items.empty()) return Value::na();
    for (const auto& v : arr->items) {
        if (!v.isNumber()) return Value::na();
    }
    if (op == "sum") {
        double sum = 0.0;
        for (const auto& v : arr->items) sum += v.asNumber();
        return numberValue(sum);
    }
    if (op == "avg") {
        double sum = 0.0;
        for (const auto& v : arr->items) sum += v.asNumber();
        return numberValue(sum / static_cast<double>(arr->items.size()));
    }
    double result = arr->items[0].asNumber();
    for (const auto& v : arr->items) {
        if (op == "min") result = std::min(result, v.asNumber());
        if (op == "max") result = std::max(result, v.asNumber());
    }
    if (op == "stdev") {
        double avg = 0.0;
        for (const auto& v : arr->items) avg += v.asNumber();
        avg /= static_cast<double>(arr->items.size());
        double sum = 0.0;
        for (const auto& v : arr->items) sum += (v.asNumber() - avg) * (v.asNumber() - avg);
        return numberValue(std::sqrt(sum / static_cast<double>(arr->items.size())));
    }
    return numberValue(result);
}

Value arrayCopy(const std::vector<Value>& pos) {
    if (pos.empty()) return Value::na();
    auto arr = arrayFrom(pos[0]);
    if (!arr) return Value::na();
    return Value::makeArray(arr->items, arr->tuple);
}

Value arrayReverse(const std::vector<Value>& pos) {
    if (pos.empty()) return Value::na();
    auto arr = arrayFrom(pos[0]);
    if (!arr) return Value::na();
    std::reverse(arr->items.begin(), arr->items.end());
    return Value::na();
}

Value arraySort(const std::vector<Value>& pos, const NamedArgs& named) {
    if (pos.empty()) return Value::na();
    auto arr = arrayFrom(pos[0]);
    if (!arr) return Value::na();
    int order = intArg(pos, named, 1, "order", 1);
    std::sort(arr->items.begin(), arr->items.end(), [order](const Value& a, const Value& b) {
        bool less = false;
        if (a.isNumber() && b.isNumber()) less = a.asNumber() < b.asNumber();
        else less = a.toString() < b.toString();
        return order >= 0 ? less : !less;
    });
    return Value::na();
}

Value arrayConcat(const std::vector<Value>& pos) {
    if (pos.size() < 2) return Value::na();
    auto a = arrayFrom(pos[0]);
    auto b = arrayFrom(pos[1]);
    if (!a || !b) return Value::na();
    std::vector<Value> items = a->items;
    items.insert(items.end(), b->items.begin(), b->items.end());
    return Value::makeArray(std::move(items));
}

Value arrayJoin(const std::vector<Value>& pos) {
    if (pos.empty()) return Value::na();
    auto arr = arrayFrom(pos[0]);
    if (!arr) return Value::na();
    std::string separator = pos.size() > 1 ? pos[1].toString() : "";
    std::string out;
    for (std::size_t i = 0; i < arr->items.size(); ++i) {
        if (i) out += separator;
        out += arr->items[i].toString();
    }
    return Value::string(out);
}

// ---- strings -----------------------------------------------------------

Value strToString(const std::vector<Value>& pos, const NamedArgs& named) {
    Value v = arg(pos, named, 0, "value");
    if (v.isNumber()) {
        Value fmt = arg(pos, named, 1, "format");
        if (fmt.isString()) {
            const std::string& f = fmt.asString();
            auto dot = f.find('.');
            if (dot != std::string::npos) {
                int decimals = 0;
                for (std::size_t i = dot + 1; i < f.size(); ++i) {
                    if (f[i] == '#' || f[i] == '0') ++decimals;
                }
                std::ostringstream out;
                out << std::fixed << std::setprecision(decimals) << v.asNumber();
                return Value::string(out.str());
            }
        }
    }
    return Value::string(v.toString());
}

Value strSubstring(const std::vector<Value>& pos) {
    if (pos.empty()) return Value::na();
    std::string s = pos[0].toString();
    int begin = pos.size() > 1 && pos[1].isNumber() ? static_cast<int>(pos[1].asNumber()) : 0;
    int end = pos.size() > 2 && pos[2].isNumber() ? static_cast<int>(pos[2].asNumber())
                                                   : static_cast<int>(s.size());
    if (begin < 0) begin = 0;
    if (end > static_cast<int>(s.size())) end = static_cast<int>(s.size());
    if (begin > end) return Value::string("");
    return Value::string(s.substr(static_cast<std::size_t>(begin),
                                  static_cast<std::size_t>(end - begin)));
}

Value strSplit(const std::vector<Value>& pos) {
    if (pos.empty()) return Value::makeArray({});
    std::string s = pos[0].toString();
    std::string sep = pos.size() > 1 ? pos[1].toString() : "";
    std::vector<Value> items;
    if (sep.empty()) {
        for (char c : s) items.push_back(Value::string(std::string(1, c)));
        return Value::makeArray(std::move(items));
    }
    std::size_t start = 0;
    while (true) {
        std::size_t found = s.find(sep, start);
        if (found == std::string::npos) {
            items.push_back(Value::string(s.substr(start)));
            break;
        }
        items.push_back(Value::string(s.substr(start, found - start)));
        start = found + sep.size();
    }
    return Value::makeArray(std::move(items));
}

Value strFormat(const std::vector<Value>& pos) {
    if (pos.empty()) return Value::na();
    std::string fmt = pos[0].toString();
    for (std::size_t i = 1; i < pos.size(); ++i) {
        std::string token = "{" + std::to_string(i - 1) + "}";
        std::size_t at = 0;
        while ((at = fmt.find(token, at)) != std::string::npos) {
            fmt.replace(at, token.size(), pos[i].toString());
            at += pos[i].toString().size();
        }
    }
    return Value::string(fmt);
}

Value strReplace(const std::vector<Value>& pos, bool all) {
    if (pos.size() < 3) return Value::na();
    std::string s = pos[0].toString();
    std::string from = pos[1].toString();
    std::string to = pos[2].toString();
    if (from.empty()) return Value::string(s);
    std::size_t at = 0;
    std::size_t guard = 0;
    while ((at = s.find(from, at)) != std::string::npos) {
        s.replace(at, from.size(), to);
        at += to.size();
        if (!all) break;
        if (++guard > 1'000'000) break;
    }
    return Value::string(s);
}

// ---- colours -----------------------------------------------------------

std::string normalizeHex(const std::string& in) {
    std::string out;
    for (char c : in) {
        if (c == '#') continue;
        out.push_back(c);
    }
    return out;
}

Value colorNew(const std::vector<Value>& pos, const NamedArgs& named) {
    std::string hex = normalizeHex(stringArg(pos, named, 0, "color", "#000000"));
    int transp = intArg(pos, named, 1, "transp", 0);
    transp = std::max(0, std::min(100, transp));
    if (hex.size() >= 6) hex = hex.substr(0, 6);
    while (hex.size() < 6) hex += '0';
    int alpha = static_cast<int>(std::lround(255.0 * (100 - transp) / 100.0));
    std::ostringstream out;
    out << '#' << hex << std::uppercase << std::hex << std::setw(2) << std::setfill('0') << alpha;
    return Value::color(out.str());
}

Value colorRgb(const std::vector<Value>& pos, const NamedArgs& named) {
    auto channel = [&](std::size_t index, const char* name, int fallback) {
        int v = intArg(pos, named, index, name, fallback);
        return std::max(0, std::min(255, v));
    };
    int r = channel(0, "red", 0);
    int g = channel(1, "green", 0);
    int b = channel(2, "blue", 0);
    std::ostringstream out;
    out << '#' << std::uppercase << std::hex << std::setw(2) << std::setfill('0') << r
        << std::setw(2) << g << std::setw(2) << b;
    return Value::color(out.str());
}

// ---- plotting / alerts -------------------------------------------------

void recordPlot(Engine& engine, const std::string& kind, const std::vector<Value>& pos,
                const NamedArgs& named, const Expr& call, std::size_t titleIndex, std::size_t valueIndex,
                std::size_t colorIndex, std::size_t linewidthIndex, std::size_t styleIndex) {
    PlotRecord record;
    record.kind = kind;
    record.title = stringArg(pos, named, titleIndex, "title");
    record.value = arg(pos, named, valueIndex, "series");
    record.color = arg(pos, named, colorIndex, "color");
    record.linewidth = intArg(pos, named, linewidthIndex, "linewidth", 1);
    record.style = stringArg(pos, named, styleIndex, "style");
    engine.recordPlot(std::move(record), call);
}

Value plot(Engine& engine, const Expr& call, const std::vector<Value>& pos, const NamedArgs& named) {
    recordPlot(engine, "plot", pos, named, call, 1, 0, 2, 3, 4);
    return Value::na();
}

Value plotShape(Engine& engine, const Expr& call, const std::vector<Value>& pos, const NamedArgs& named) {
    recordPlot(engine, "plotshape", pos, named, call, 1, 0, 4, 1, 2);
    return Value::na();
}

Value plotChar(Engine& engine, const Expr& call, const std::vector<Value>& pos, const NamedArgs& named) {
    recordPlot(engine, "plotchar", pos, named, call, 1, 0, 4, 1, 2);
    return Value::na();
}

Value plotCandle(Engine& engine, const Expr& call, const std::vector<Value>& pos, const NamedArgs& named) {
    PlotRecord record;
    record.kind = "plotcandle";
    record.title = stringArg(pos, named, 4, "title");
    record.value = arg(pos, named, 3, "close");
    record.color = arg(pos, named, 5, "color");
    engine.recordPlot(std::move(record), call);
    return Value::na();
}

Value bgcolor(Engine& engine, const Expr& call, const std::vector<Value>& pos, const NamedArgs& named) {
    PlotRecord record;
    record.kind = "bgcolor";
    record.value = arg(pos, named, 0, "color");
    record.color = record.value;
    record.title = stringArg(pos, named, 1, "title");
    engine.recordPlot(std::move(record), call);
    return Value::na();
}

Value hline(Engine& engine, const Expr& call, const std::vector<Value>& pos, const NamedArgs& named) {
    PlotRecord record;
    record.kind = "hline";
    record.value = arg(pos, named, 0, "price");
    record.title = stringArg(pos, named, 1, "title");
    record.color = arg(pos, named, 2, "color");
    engine.recordPlot(std::move(record), call);
    return Value::na();
}

Value fillPlot(Engine& engine, const Expr& call, const std::vector<Value>& pos, const NamedArgs& named) {
    PlotRecord record;
    record.kind = "fill";
    record.value = arg(pos, named, 0, "plot1");
    record.color = arg(pos, named, 2, "color");
    engine.recordPlot(std::move(record), call);
    return Value::na();
}

Value alertFn(Engine& engine, const std::vector<Value>& pos, const NamedArgs& named) {
    AlertRecord record;
    record.message = stringArg(pos, named, 0, "message");
    record.frequency = stringArg(pos, named, 1, "freq", "alert.freq_once_per_bar");
    engine.recordAlert(std::move(record));
    return Value::na();
}

Value alertCondition(Engine& engine, const std::vector<Value>& pos, const NamedArgs& named) {
    Value condition = arg(pos, named, 0, "condition");
    if (condition.truthy()) {
        AlertRecord record;
        record.message = stringArg(pos, named, 2, "message",
                                   stringArg(pos, named, 1, "title", "alertcondition"));
        record.frequency = "alertcondition";
        engine.recordAlert(std::move(record));
    }
    return Value::na();
}

// ---- input -------------------------------------------------------------

std::string inputKey(const std::string& name, const Expr& call, const std::vector<Value>& pos,
                     const NamedArgs& named) {
    std::string title = stringArg(pos, named, 1, "title");
    if (!title.empty()) return title;
    return name + "#" + std::to_string(call.loc.line) + ":" + std::to_string(call.loc.column);
}

Value inputValue(Engine& engine, const std::string& name, const Expr& call,
                 const std::vector<Value>& pos, const NamedArgs& named) {
    Value fallback = arg(pos, named, 0, "defval");
    std::string key = inputKey(name, call, pos, named);
    auto it = engine.options().inputs.find(key);
    if (it != engine.options().inputs.end()) return it->second;
    std::string title = stringArg(pos, named, 1, "title");
    if (!title.empty()) {
        auto byTitle = engine.options().inputs.find(title);
        if (byTitle != engine.options().inputs.end()) return byTitle->second;
    }
    return fallback;
}

// ---- time --------------------------------------------------------------

Value timePart(const Engine& engine, const std::string& part, double epochSeconds) {
    (void)engine;
    const UtcDateTime tm = utcDateTime(static_cast<std::int64_t>(epochSeconds));
    if (part == "year") return Value::number(tm.year);
    if (part == "month") return Value::number(tm.month);
    if (part == "dayofmonth") return Value::number(tm.day);
    if (part == "hour") return Value::number(tm.hour);
    if (part == "minute") return Value::number(tm.minute);
    if (part == "second") return Value::number(tm.second);
    if (part == "dayofweek") return Value::number(tm.weekday + 1);
    return Value::na();
}

Value timeFn(const Engine& engine, const std::vector<Value>& pos, const NamedArgs& named,
             const char* part) {
    Value t = arg(pos, named, 0, "time");
    double epoch = t.isNumber() ? t.asNumber()
                                : static_cast<double>(engine.currentBar().time);
    return timePart(engine, part, epoch);
}

// ---- extended ta -------------------------------------------------------

double wmaOf(const std::deque<Value>& window) {
    double weighted = 0.0;
    double weights = 0.0;
    int weight = 1;
    for (const auto& v : window) {
        weighted += v.asNumber() * weight;
        weights += weight;
        ++weight;
    }
    return weights == 0.0 ? kNaN : weighted / weights;
}

double wmaOf(const std::deque<double>& window) {
    double weighted = 0.0;
    double weights = 0.0;
    int weight = 1;
    for (double value : window) {
        weighted += value * weight;
        weights += weight;
        ++weight;
    }
    return weights == 0.0 ? kNaN : weighted / weights;
}

bool pushWindow(std::deque<Value>& window, const Value& value, int length) {
    if (length <= 0) return false;
    window.push_back(value);
    while (static_cast<int>(window.size()) > length) window.pop_front();
    return static_cast<int>(window.size()) >= length && allNumbers(window);
}

Value naTuple(std::size_t size) {
    std::vector<Value> values(size, Value::na());
    return Value::makeTuple(std::move(values));
}

Value taMacd(Engine& engine, const Expr& call, const std::vector<Value>& pos,
             const NamedArgs& named) {
    Value source = arg(pos, named, 0, "source");
    int fast = intArg(pos, named, 1, "fastLength", 12);
    int slow = intArg(pos, named, 2, "slowLength", 26);
    int signal = intArg(pos, named, 3, "signalLength", 9);
    if (source.isNa() || !source.isNumber() || fast <= 0 || slow <= 0 || signal <= 0) {
        return naTuple(3);
    }
    CallState& st = engine.callState(call);
    double fastValue = st.smooth[0].ema(source.asNumber(), fast);
    double slowValue = st.smooth[1].ema(source.asNumber(), slow);
    if (std::isnan(fastValue) || std::isnan(slowValue)) return naTuple(3);
    double macdValue = fastValue - slowValue;
    double signalValue = st.smooth[2].ema(macdValue, signal);
    double hist = std::isnan(signalValue) ? kNaN : macdValue - signalValue;
    return Value::makeTuple({numberValue(macdValue), numberValue(signalValue),
                             numberValue(hist)});
}

Value taBollinger(Engine& engine, const Expr& call, const std::vector<Value>& pos,
                  const NamedArgs& named, bool widthOnly) {
    Value source = arg(pos, named, 0, "source");
    int length = intArg(pos, named, 1, "length", 20);
    double mult = numberArg(pos, named, 2, "mult", 2.0);
    if (length <= 0) return widthOnly ? Value::na() : naTuple(3);
    CallState& st = engine.callState(call, widthOnly ? "bbw" : "bb");
    if (!pushWindow(st.window, source, length)) {
        return widthOnly ? Value::na() : naTuple(3);
    }
    double middle = mean(st.window);
    double deviation = std::sqrt(populationVariance(st.window));
    double upper = middle + mult * deviation;
    double lower = middle - mult * deviation;
    if (widthOnly) {
        return middle == 0.0 ? Value::na() : numberValue((upper - lower) / middle * 100.0);
    }
    return Value::makeTuple(
        {numberValue(middle), numberValue(upper), numberValue(lower)});
}

Value taStoch(Engine& engine, const Expr& call, const std::vector<Value>& pos,
              const NamedArgs& named) {
    Value source = arg(pos, named, 0, "source");
    Value high = arg(pos, named, 1, "high", Value::number(engine.currentBar().high));
    Value low = arg(pos, named, 2, "low", Value::number(engine.currentBar().low));
    int length = intArg(pos, named, 3, "length", 14);
    if (length <= 0) return Value::na();
    CallState& st = engine.callState(call);
    st.window.push_back(source);
    st.numbers.push_back(high.numberOrNaN());
    st.numbers2.push_back(low.numberOrNaN());
    while (static_cast<int>(st.window.size()) > length) st.window.pop_front();
    while (static_cast<int>(st.numbers.size()) > length) st.numbers.pop_front();
    while (static_cast<int>(st.numbers2.size()) > length) st.numbers2.pop_front();
    if (static_cast<int>(st.window.size()) < length || !allNumbers(st.window) ||
        static_cast<int>(st.numbers.size()) < length ||
        static_cast<int>(st.numbers2.size()) < length) {
        return Value::na();
    }
    double highest = *std::max_element(st.numbers.begin(), st.numbers.end());
    double lowest = *std::min_element(st.numbers2.begin(), st.numbers2.end());
    if (highest == lowest || !source.isNumber()) return Value::na();
    return numberValue(100.0 * (source.asNumber() - lowest) / (highest - lowest));
}

Value taCci(Engine& engine, const Expr& call, const std::vector<Value>& pos,
            const NamedArgs& named) {
    Value source = arg(pos, named, 0, "source");
    int length = intArg(pos, named, 1, "length", 20);
    if (length <= 0) return Value::na();
    CallState& st = engine.callState(call);
    if (!pushWindow(st.window, source, length)) return Value::na();
    double average = mean(st.window);
    double deviation = 0.0;
    for (const auto& v : st.window) deviation += std::fabs(v.asNumber() - average);
    deviation /= static_cast<double>(st.window.size());
    if (deviation == 0.0) return Value::number(0.0);
    return numberValue((source.asNumber() - average) / (0.015 * deviation));
}

Value taDmi(Engine& engine, const Expr& call, const std::vector<Value>& pos,
            const NamedArgs& named) {
    int diLength = intArg(pos, named, 0, "diLength", 14);
    int adxLength = intArg(pos, named, 1, "adxSmoothing", 14);
    const Bar& bar = engine.currentBar();
    if (diLength <= 0 || adxLength <= 0) return naTuple(3);
    CallState& st = engine.callState(call);
    if (!st.b1) {
        st.b1 = true;
        st.d4 = bar.close;
        st.d5 = bar.high;
        st.d6 = bar.low;
        return naTuple(3);
    }
    double upMove = bar.high - st.d5;
    double downMove = st.d6 - bar.low;
    double plusDm = (upMove > downMove && upMove > 0.0) ? upMove : 0.0;
    double minusDm = (downMove > upMove && downMove > 0.0) ? downMove : 0.0;
    double tr = std::max(bar.high - bar.low,
                         std::max(std::fabs(bar.high - st.d4), std::fabs(bar.low - st.d4)));
    st.d4 = bar.close;
    st.d5 = bar.high;
    st.d6 = bar.low;
    double trRma = st.smooth[0].rma(tr, diLength);
    double plusRma = st.smooth[1].rma(plusDm, diLength);
    double minusRma = st.smooth[2].rma(minusDm, diLength);
    if (std::isnan(trRma) || std::isnan(plusRma) || std::isnan(minusRma) || trRma == 0.0) {
        return naTuple(3);
    }
    double plusDi = 100.0 * plusRma / trRma;
    double minusDi = 100.0 * minusRma / trRma;
    double sum = plusDi + minusDi;
    double dx = sum == 0.0 ? 0.0 : 100.0 * std::fabs(plusDi - minusDi) / sum;
    double adx = st.smooth[3].rma(dx, adxLength);
    return Value::makeTuple({numberValue(plusDi), numberValue(minusDi), numberValue(adx)});
}

Value taSupertrend(Engine& engine, const Expr& call, const std::vector<Value>& pos,
                   const NamedArgs& named) {
    double factor = numberArg(pos, named, 0, "factor", 3.0);
    int atrLength = intArg(pos, named, 1, "atrPeriod", 10);
    const Bar& bar = engine.currentBar();
    if (atrLength <= 0 || std::isnan(factor)) return naTuple(2);
    CallState& st = engine.callState(call);
    double tr = bar.high - bar.low;
    if (engine.barIndex() > 0) {
        const Bar& prev = engine.bars()[static_cast<std::size_t>(engine.barIndex() - 1)];
        tr = std::max(tr, std::max(std::fabs(bar.high - prev.close),
                                   std::fabs(bar.low - prev.close)));
    }
    double atr = st.smooth[0].rma(tr, atrLength);
    if (std::isnan(atr)) return naTuple(2);
    double hl2 = (bar.high + bar.low) * 0.5;
    double basicUpper = hl2 + factor * atr;
    double basicLower = hl2 - factor * atr;
    if (!st.b1) {
        st.b1 = true;
        st.d1 = basicUpper;
        st.d2 = basicLower;
        st.d3 = basicLower;
        st.d4 = bar.close;
        st.i1 = 1;
        return Value::makeTuple({numberValue(st.d3), Value::number(1.0)});
    }
    double upper = (basicUpper < st.d1 || st.d4 > st.d1) ? basicUpper : st.d1;
    double lower = (basicLower > st.d2 || st.d4 < st.d2) ? basicLower : st.d2;
    int direction = st.i1;
    if (st.i1 == 1 && bar.close < lower) direction = -1;
    else if (st.i1 == -1 && bar.close > upper) direction = 1;
    double supertrend = direction == 1 ? lower : upper;
    st.d1 = upper;
    st.d2 = lower;
    st.d3 = supertrend;
    st.d4 = bar.close;
    st.i1 = direction;
    return Value::makeTuple({numberValue(supertrend), Value::number(direction)});
}

Value taSar(Engine& engine, const Expr& call, const std::vector<Value>& pos,
            const NamedArgs& named) {
    double start = numberArg(pos, named, 0, "start", 0.02);
    double increment = numberArg(pos, named, 1, "increment", 0.02);
    double maximum = numberArg(pos, named, 2, "maximum", 0.2);
    const Bar& bar = engine.currentBar();
    if (std::isnan(start) || std::isnan(increment) || std::isnan(maximum)) return Value::na();
    CallState& st = engine.callState(call);

    if (!st.b1) {
        bool up = true;
        if (engine.barIndex() > 0) {
            const Bar& prev = engine.bars()[static_cast<std::size_t>(engine.barIndex() - 1)];
            up = bar.close >= prev.close;
        }
        st.b1 = true;
        st.i1 = up ? 1 : -1;
        st.d1 = up ? bar.low : bar.high;
        st.d2 = up ? bar.high : bar.low;
        st.d3 = start;
        st.d4 = bar.close;
        return numberValue(st.d1);
    }

    double sar = st.d1 + st.d3 * (st.d2 - st.d1);
    if (st.i1 == 1) {
        sar = std::min(sar, bar.low);
        if (bar.low < sar) {
            st.i1 = -1;
            sar = st.d2;
            st.d2 = bar.low;
            st.d3 = start;
        } else if (bar.high > st.d2) {
            st.d2 = bar.high;
            st.d3 = std::min(maximum, st.d3 + increment);
        }
    } else {
        sar = std::max(sar, bar.high);
        if (bar.high > sar) {
            st.i1 = 1;
            sar = st.d2;
            st.d2 = bar.high;
            st.d3 = start;
        } else if (bar.low < st.d2) {
            st.d2 = bar.low;
            st.d3 = std::min(maximum, st.d3 + increment);
        }
    }
    st.d1 = sar;
    st.d4 = bar.close;
    return numberValue(sar);
}

Value taAlma(Engine& engine, const Expr& call, const std::vector<Value>& pos,
             const NamedArgs& named) {
    Value source = arg(pos, named, 0, "source");
    int length = intArg(pos, named, 1, "length", 9);
    double offset = numberArg(pos, named, 2, "offset", 0.85);
    double sigma = numberArg(pos, named, 3, "sigma", 6.0);
    if (length <= 0 || std::isnan(offset) || std::isnan(sigma)) return Value::na();
    CallState& st = engine.callState(call);
    if (!pushWindow(st.window, source, length)) return Value::na();
    double weighted = 0.0;
    double weightSum = 0.0;
    int i = 0;
    for (const auto& v : st.window) {
        double m = offset * (length - 1);
        double s = static_cast<double>(length) / sigma;
        double weight = std::exp(-((i - m) * (i - m)) / (2.0 * s * s));
        weighted += weight * v.asNumber();
        weightSum += weight;
        ++i;
    }
    return weightSum == 0.0 ? Value::na() : numberValue(weighted / weightSum);
}

Value taHma(Engine& engine, const Expr& call, const std::vector<Value>& pos,
            const NamedArgs& named) {
    Value source = arg(pos, named, 0, "source");
    int length = intArg(pos, named, 1, "length", 9);
    if (length <= 0) return Value::na();
    int half = length / 2;
    if (half <= 0) half = 1;
    int finalLength = static_cast<int>(std::sqrt(static_cast<double>(length)));
    if (finalLength <= 0) finalLength = 1;
    CallState& st = engine.callState(call);
    if (!pushWindow(st.window, source, length)) return Value::na();
    std::deque<Value> halfWindow;
    for (int i = 0; i < half; ++i) {
        halfWindow.push_back(
            st.window[st.window.size() - 1 - static_cast<std::size_t>(half - 1 - i)]);
    }
    double halfWma = wmaOf(halfWindow);
    double fullWma = wmaOf(st.window);
    double composite = 2.0 * halfWma - fullWma;
    st.numbers2.push_back(composite);
    while (static_cast<int>(st.numbers2.size()) > finalLength) st.numbers2.pop_front();
    if (static_cast<int>(st.numbers2.size()) < finalLength) return Value::na();
    return numberValue(wmaOf(st.numbers2));
}

Value taVwma(Engine& engine, const Expr& call, const std::vector<Value>& pos,
             const NamedArgs& named) {
    Value source = arg(pos, named, 0, "source");
    int length = intArg(pos, named, 1, "length", 20);
    const Bar& bar = engine.currentBar();
    if (length <= 0 || !source.isNumber()) return Value::na();
    CallState& st = engine.callState(call);
    st.window.push_back(source);
    st.numbers.push_back(bar.volume);
    while (static_cast<int>(st.window.size()) > length) st.window.pop_front();
    while (static_cast<int>(st.numbers.size()) > length) st.numbers.pop_front();
    if (static_cast<int>(st.window.size()) < length || !allNumbers(st.window)) return Value::na();
    double weighted = 0.0;
    double volume = 0.0;
    for (std::size_t i = 0; i < st.window.size(); ++i) {
        weighted += st.window[i].asNumber() * st.numbers[i];
        volume += st.numbers[i];
    }
    return volume == 0.0 ? Value::na() : numberValue(weighted / volume);
}

Value taSwma(Engine& engine, const Expr& call, const std::vector<Value>& pos,
             const NamedArgs& named) {
    Value source = arg(pos, named, 0, "source");
    CallState& st = engine.callState(call);
    st.window.push_back(source);
    while (st.window.size() > 4) st.window.pop_front();
    if (st.window.size() < 4 || !allNumbers(st.window)) return Value::na();
    double values[4] = {st.window[0].asNumber(), st.window[1].asNumber(),
                        st.window[2].asNumber(), st.window[3].asNumber()};
    return numberValue((values[0] + 2.0 * values[1] + 2.0 * values[2] + values[3]) / 6.0);
}

Value taLinreg(Engine& engine, const Expr& call, const std::vector<Value>& pos,
               const NamedArgs& named) {
    Value source = arg(pos, named, 0, "source");
    int length = intArg(pos, named, 1, "length", 14);
    int offset = intArg(pos, named, 2, "offset", 0);
    if (length <= 1) return Value::na();
    CallState& st = engine.callState(call);
    if (!pushWindow(st.window, source, length)) return Value::na();
    double meanX = (length - 1) * 0.5;
    double meanY = mean(st.window);
    double covariance = 0.0;
    double variance = 0.0;
    int i = 0;
    for (const auto& v : st.window) {
        double dx = i - meanX;
        covariance += dx * (v.asNumber() - meanY);
        variance += dx * dx;
        ++i;
    }
    if (variance == 0.0) return numberValue(meanY);
    double slope = covariance / variance;
    double intercept = meanY - slope * meanX;
    return numberValue(intercept + slope * (length - 1 - offset));
}

Value taCorrelation(Engine& engine, const Expr& call, const std::vector<Value>& pos,
                    const NamedArgs& named) {
    Value first = arg(pos, named, 0, "source1");
    Value second = arg(pos, named, 1, "source2");
    int length = intArg(pos, named, 2, "length", 20);
    if (length <= 1 || !first.isNumber() || !second.isNumber()) return Value::na();
    CallState& st = engine.callState(call);
    st.window.push_back(first);
    st.numbers.push_back(second.asNumber());
    while (static_cast<int>(st.window.size()) > length) st.window.pop_front();
    while (static_cast<int>(st.numbers.size()) > length) st.numbers.pop_front();
    if (static_cast<int>(st.window.size()) < length || !allNumbers(st.window)) return Value::na();
    double meanA = mean(st.window);
    double meanB = 0.0;
    for (double v : st.numbers) meanB += v;
    meanB /= static_cast<double>(st.numbers.size());
    double covariance = 0.0;
    double varianceA = 0.0;
    double varianceB = 0.0;
    for (std::size_t i = 0; i < st.window.size(); ++i) {
        double da = st.window[i].asNumber() - meanA;
        double db = st.numbers[i] - meanB;
        covariance += da * db;
        varianceA += da * da;
        varianceB += db * db;
    }
    if (varianceA == 0.0 || varianceB == 0.0) return Value::na();
    return numberValue(covariance / std::sqrt(varianceA * varianceB));
}

const Expr* positionalExpr(const Expr& call, std::size_t index) {
    std::size_t seen = 0;
    for (const auto& a : call.args) {
        if (!a.name.empty()) continue;
        if (seen++ == index) return a.value.get();
    }
    return nullptr;
}

const Expr* namedExpr(const Expr& call, const char* name) {
    for (const auto& a : call.args) {
        if (a.name == name) return a.value.get();
    }
    return nullptr;
}

Value pivotValue(Engine& engine, const Expr& call, const std::vector<Value>& pos,
                 const NamedArgs& named, bool high) {
    bool hasSource = named.count("source") != 0 || pos.size() >= 3;
    int left = hasSource ? intArg(pos, named, 1, "leftbars", 1)
                         : intArg(pos, named, 0, "leftbars", 1);
    int right = hasSource ? intArg(pos, named, 2, "rightbars", 1)
                          : intArg(pos, named, 1, "rightbars", 1);
    if (left < 0 || right < 0) return Value::na();
    int index = engine.barIndex();
    int pivotIndex = index - right;
    if (pivotIndex - left < 0) return Value::na();
    const Expr* sourceExpr = hasSource ? positionalExpr(call, 0) : nullptr;
    if (hasSource && !sourceExpr) sourceExpr = namedExpr(call, "source");
    auto valueAt = [&](int offset) -> double {
        Value value;
        if (sourceExpr) {
            value = engine.seriesAt(*sourceExpr, offset);
        } else {
            value = engine.builtinBarValue(high ? "high" : "low", index - offset);
        }
        return value.isNumber() ? value.asNumber() : kNaN;
    };
    double pivot = valueAt(right);
    if (std::isnan(pivot)) return Value::na();
    for (int i = 1; i <= left; ++i) {
        double value = valueAt(right + i);
        if (std::isnan(value) || (high ? value >= pivot : value <= pivot)) return Value::na();
    }
    for (int i = 1; i <= right; ++i) {
        double value = valueAt(right - i);
        if (std::isnan(value) || (high ? value >= pivot : value <= pivot)) return Value::na();
    }
    return Value::number(pivot);
}

Value taCross(Engine& engine, const Expr& call, const std::vector<Value>& pos,
              const NamedArgs& named) {
    Value first = arg(pos, named, 0, "source1");
    Value second = arg(pos, named, 1, "source2");
    CallState& st = engine.callState(call);
    bool crossed = false;
    if (st.b1 && st.v1.isNumber() && st.v2.isNumber() && first.isNumber() && second.isNumber()) {
        crossed = (st.v1.asNumber() <= st.v2.asNumber() && first.asNumber() > second.asNumber()) ||
                  (st.v1.asNumber() >= st.v2.asNumber() && first.asNumber() < second.asNumber());
    }
    st.v1 = first;
    st.v2 = second;
    st.b1 = true;
    return Value::boolean(crossed);
}

Value taRisingFalling(Engine& engine, const Expr& call, const std::vector<Value>& pos,
                      const NamedArgs& named, bool rising) {
    Value source = arg(pos, named, 0, "source");
    int length = intArg(pos, named, 1, "length", 1);
    if (length <= 0) return Value::boolean(false);
    CallState& st = engine.callState(call, rising ? "rising" : "falling");
    st.window.push_back(source);
    while (static_cast<int>(st.window.size()) > length + 1) st.window.pop_front();
    if (static_cast<int>(st.window.size()) < length + 1 || !allNumbers(st.window)) {
        return Value::boolean(false);
    }
    for (int i = 0; i < length; ++i) {
        double a = st.window[static_cast<std::size_t>(i)].asNumber();
        double b = st.window[static_cast<std::size_t>(i + 1)].asNumber();
        if (rising ? !(a < b) : !(a > b)) return Value::boolean(false);
    }
    return Value::boolean(true);
}

Value taExtremeBars(Engine& engine, const Expr& call, const std::vector<Value>& pos,
                    const NamedArgs& named, bool highest) {
    Value source = arg(pos, named, 0, "source");
    int length = intArg(pos, named, 1, "length", 14);
    if (length <= 0) return Value::na();
    CallState& st = engine.callState(call, highest ? "highestbars" : "lowestbars");
    if (!pushWindow(st.window, source, length)) return Value::na();
    int best = 0;
    double bestValue = st.window[0].asNumber();
    for (std::size_t i = 1; i < st.window.size(); ++i) {
        double value = st.window[i].asNumber();
        if (highest ? value >= bestValue : value <= bestValue) {
            bestValue = value;
            best = static_cast<int>(i);
        }
    }
    return Value::number(static_cast<double>(best - static_cast<int>(st.window.size()) + 1));
}

Value taMfi(Engine& engine, const Expr& call, const std::vector<Value>& pos,
            const NamedArgs& named) {
    Value source = arg(pos, named, 0, "source",
                       Value::number((engine.currentBar().high + engine.currentBar().low +
                                      engine.currentBar().close) / 3.0));
    int length = intArg(pos, named, 1, "length", 14);
    if (length <= 0 || !source.isNumber()) return Value::na();
    CallState& st = engine.callState(call);
    double money = source.asNumber() * engine.currentBar().volume;
    if (!st.b1) {
        st.b1 = true;
        st.v1 = source;
        return Value::na();
    }
    double positive = source.asNumber() > st.v1.asNumber() ? money : 0.0;
    double negative = source.asNumber() < st.v1.asNumber() ? money : 0.0;
    st.v1 = source;
    st.numbers.push_back(positive);
    st.numbers2.push_back(negative);
    while (static_cast<int>(st.numbers.size()) > length) st.numbers.pop_front();
    while (static_cast<int>(st.numbers2.size()) > length) st.numbers2.pop_front();
    if (static_cast<int>(st.numbers.size()) < length) return Value::na();
    double posSum = std::accumulate(st.numbers.begin(), st.numbers.end(), 0.0);
    double negSum = std::accumulate(st.numbers2.begin(), st.numbers2.end(), 0.0);
    if (negSum == 0.0) return Value::number(100.0);
    return numberValue(100.0 - 100.0 / (1.0 + posSum / negSum));
}

Value taObv(Engine& engine, const Expr& call, const std::vector<Value>& pos,
            const NamedArgs& named) {
    (void)pos;
    (void)named;
    const Bar& bar = engine.currentBar();
    CallState& st = engine.callState(call);
    if (!st.b1) {
        st.b1 = true;
        st.v1 = Value::number(bar.close);
        st.d1 = bar.volume;
        return numberValue(st.d1);
    }
    double previous = st.v1.isNumber() ? st.v1.asNumber() : bar.close;
    if (bar.close > previous) st.d1 += bar.volume;
    else if (bar.close < previous) st.d1 -= bar.volume;
    st.v1 = Value::number(bar.close);
    return numberValue(st.d1);
}

Value taCmo(Engine& engine, const Expr& call, const std::vector<Value>& pos,
            const NamedArgs& named) {
    Value source = arg(pos, named, 0, "source");
    int length = intArg(pos, named, 1, "length", 14);
    if (length <= 0 || !source.isNumber()) return Value::na();
    CallState& st = engine.callState(call);
    if (!st.b1) {
        st.b1 = true;
        st.v1 = source;
        return Value::na();
    }
    double previous = st.v1.isNumber() ? st.v1.asNumber() : source.asNumber();
    double change = source.asNumber() - previous;
    st.v1 = source;
    st.numbers.push_back(std::max(change, 0.0));
    st.numbers2.push_back(std::max(-change, 0.0));
    while (static_cast<int>(st.numbers.size()) > length) st.numbers.pop_front();
    while (static_cast<int>(st.numbers2.size()) > length) st.numbers2.pop_front();
    if (static_cast<int>(st.numbers.size()) < length) return Value::na();
    double gains = std::accumulate(st.numbers.begin(), st.numbers.end(), 0.0);
    double losses = std::accumulate(st.numbers2.begin(), st.numbers2.end(), 0.0);
    if (gains + losses == 0.0) return Value::number(0.0);
    return numberValue(100.0 * (gains - losses) / (gains + losses));
}

Value taTsi(Engine& engine, const Expr& call, const std::vector<Value>& pos,
            const NamedArgs& named) {
    Value source = arg(pos, named, 0, "source");
    int shortLength = intArg(pos, named, 1, "short", 13);
    int longLength = intArg(pos, named, 2, "long", 25);
    if (!source.isNumber() || shortLength <= 0 || longLength <= 0) return Value::na();
    CallState& st = engine.callState(call);
    if (!st.b1) {
        st.b1 = true;
        st.v1 = source;
        return Value::na();
    }
    double previous = st.v1.isNumber() ? st.v1.asNumber() : source.asNumber();
    double change = source.asNumber() - previous;
    st.v1 = source;
    double longEma = st.smooth[0].ema(change, longLength);
    double longAbs = st.smooth[1].ema(std::fabs(change), longLength);
    if (std::isnan(longEma) || std::isnan(longAbs)) return Value::na();
    double shortEma = st.smooth[2].ema(longEma, shortLength);
    double shortAbs = st.smooth[3].ema(longAbs, shortLength);
    if (std::isnan(shortEma) || std::isnan(shortAbs) || shortAbs == 0.0) return Value::na();
    return numberValue(100.0 * shortEma / shortAbs);
}

Value taWpr(Engine& engine, const Expr& call, const std::vector<Value>& pos,
            const NamedArgs& named) {
    int length = intArg(pos, named, 0, "length", 14);
    if (length <= 0) return Value::na();
    const Bar& bar = engine.currentBar();
    CallState& st = engine.callState(call);
    st.numbers.push_back(bar.high);
    st.numbers2.push_back(bar.low);
    while (static_cast<int>(st.numbers.size()) > length) st.numbers.pop_front();
    while (static_cast<int>(st.numbers2.size()) > length) st.numbers2.pop_front();
    if (static_cast<int>(st.numbers.size()) < length) return Value::na();
    double highest = *std::max_element(st.numbers.begin(), st.numbers.end());
    double lowest = *std::min_element(st.numbers2.begin(), st.numbers2.end());
    if (highest == lowest) return Value::na();
    return numberValue(-100.0 * (highest - bar.close) / (highest - lowest));
}

Value taCog(Engine& engine, const Expr& call, const std::vector<Value>& pos,
            const NamedArgs& named) {
    Value source = arg(pos, named, 0, "source");
    int length = intArg(pos, named, 1, "length", 10);
    if (length <= 0) return Value::na();
    CallState& st = engine.callState(call);
    if (!pushWindow(st.window, source, length)) return Value::na();
    double weighted = 0.0;
    double sum = 0.0;
    int i = 1;
    for (const auto& v : st.window) {
        weighted += i * v.asNumber();
        sum += v.asNumber();
        ++i;
    }
    if (sum == 0.0) return Value::na();
    return numberValue(-weighted / sum + (length + 1) / 2.0);
}

Value taKeltner(Engine& engine, const Expr& call, const std::vector<Value>& pos,
                const NamedArgs& named, bool widthOnly) {
    Value source = arg(pos, named, 0, "source");
    int length = intArg(pos, named, 1, "length", 20);
    double mult = numberArg(pos, named, 2, "mult", 2.0);
    Value useTrueRange = arg(pos, named, 3, "useTrueRange", Value::boolean(true));
    if (length <= 0 || !source.isNumber()) return widthOnly ? Value::na() : naTuple(3);
    CallState& st = engine.callState(call, widthOnly ? "kcw" : "kc");
    double basis = st.smooth[0].ema(source.asNumber(), length);
    if (std::isnan(basis)) return widthOnly ? Value::na() : naTuple(3);
    double range = 0.0;
    if (useTrueRange.truthy()) {
        const Bar& bar = engine.currentBar();
        double tr = bar.high - bar.low;
        if (engine.barIndex() > 0) {
            const Bar& prev = engine.bars()[static_cast<std::size_t>(engine.barIndex() - 1)];
            tr = std::max(tr, std::max(std::fabs(bar.high - prev.close),
                                       std::fabs(bar.low - prev.close)));
        }
        range = st.smooth[1].rma(tr, length);
    } else {
        range = engine.currentBar().high - engine.currentBar().low;
    }
    if (std::isnan(range)) return widthOnly ? Value::na() : naTuple(3);
    double upper = basis + mult * range;
    double lower = basis - mult * range;
    if (widthOnly) {
        return basis == 0.0 ? Value::na() : numberValue((upper - lower) / basis * 100.0);
    }
    return Value::makeTuple({numberValue(basis), numberValue(upper), numberValue(lower)});
}

Value taPercentile(Engine& engine, const Expr& call, const std::vector<Value>& pos,
                   const NamedArgs& named, bool linear) {
    Value source = arg(pos, named, 0, "source");
    int length = intArg(pos, named, 1, "length", 100);
    double percentage = numberArg(pos, named, 2, "percentage", 50.0);
    if (length <= 0 || std::isnan(percentage)) return Value::na();
    CallState& st = engine.callState(call, linear ? "percentile_linear" : "percentile_rank");
    if (!pushWindow(st.window, source, length)) return Value::na();
    std::vector<double> values;
    values.reserve(st.window.size());
    for (const auto& v : st.window) values.push_back(v.asNumber());
    std::sort(values.begin(), values.end());
    percentage = std::clamp(percentage, 0.0, 100.0);
    if (linear) {
        double rank = percentage / 100.0 * static_cast<double>(values.size() - 1);
        std::size_t low = static_cast<std::size_t>(std::floor(rank));
        std::size_t high = static_cast<std::size_t>(std::ceil(rank));
        double fraction = rank - static_cast<double>(low);
        double result = values[low] + (values[high] - values[low]) * fraction;
        return numberValue(result);
    }
    std::size_t rank = static_cast<std::size_t>(
        std::ceil(percentage / 100.0 * static_cast<double>(values.size())));
    if (rank == 0) rank = 1;
    if (rank > values.size()) rank = values.size();
    return numberValue(values[rank - 1]);
}

std::int64_t vwapBucket(std::int64_t time, const std::string& anchor) {
    std::string key;
    for (char c : anchor) {
        if (c >= 'a' && c <= 'z') key.push_back(static_cast<char>(c - 'a' + 'A'));
        else key.push_back(c);
    }
    if (key == "W" || key == "1W" || key == "WEEK") {
        return (time + 3 * 86400) / 604800;
    }
    if (key == "M" || key == "1M" || key == "MONTH") {
        const UtcDateTime tm = utcDateTime(time);
        return static_cast<std::int64_t>(tm.year) * 12 + static_cast<std::int64_t>(tm.month - 1);
    }
    if (key == "Y" || key == "YEAR") {
        return utcDateTime(time).year;
    }
    return time / 86400;
}

Value taVwap(Engine& engine, const Expr& call, const std::vector<Value>& pos,
             const NamedArgs& named) {
    const Bar& bar = engine.currentBar();
    Value source = arg(pos, named, 0, "source",
                       Value::number((bar.high + bar.low + bar.close) / 3.0));
    std::string anchor = stringArg(pos, named, 1, "anchor", "D");
    double stdevMult = numberArg(pos, named, 2, "stdev_mult", kNaN);
    if (!source.isNumber()) return std::isnan(stdevMult) ? Value::na() : naTuple(3);
    CallState& st = engine.callState(call);
    std::int64_t bucket = vwapBucket(bar.time, anchor);
    if (!st.b1 || bucket != st.tvars[0]) {
        st.b1 = true;
        st.tvars[0] = bucket;
        st.d1 = 0.0;
        st.d2 = 0.0;
        st.d3 = 0.0;
    }
    double price = source.asNumber();
    double volume = bar.volume > 0.0 ? bar.volume : 1.0;
    st.d1 += price * volume;
    st.d2 += volume;
    st.d3 += price * price * volume;
    if (st.d2 == 0.0) return std::isnan(stdevMult) ? Value::na() : naTuple(3);
    double vwap = st.d1 / st.d2;
    if (std::isnan(stdevMult)) return numberValue(vwap);
    double variance = st.d3 / st.d2 - vwap * vwap;
    double deviation = variance <= 0.0 ? 0.0 : std::sqrt(variance);
    return Value::makeTuple({numberValue(vwap),
                             numberValue(vwap + stdevMult * deviation),
                             numberValue(vwap - stdevMult * deviation)});
}

// ---- drawing objects ---------------------------------------------------

bool isDrawingKindName(const std::string& name) {
    return name == "label" || name == "line" || name == "box" || name == "table" ||
           name == "linefill";
}

Value drawingNew(Engine& engine, const std::string& kind, const std::vector<Value>& pos,
                 const NamedArgs& named) {
    auto object = std::make_shared<ObjectValue>();
    object->typeName = kind;

    auto pick = [&](std::size_t index, const char* name, Value fallback = Value::na()) {
        return arg(pos, named, index, name, fallback);
    };
    auto set = [&](const char* name, const Value& value) {
        if (!value.isNa()) object->set(name, value);
    };
    auto setIndexed = [&](std::size_t index, const char* name) {
        set(name, pick(index, name));
    };

    if (kind == "label") {
        setIndexed(0, "x");
        setIndexed(1, "y");
        setIndexed(2, "text");
        setIndexed(3, "xloc");
        setIndexed(4, "yloc");
        setIndexed(5, "color");
        setIndexed(6, "style");
        setIndexed(7, "textcolor");
        setIndexed(8, "size");
        setIndexed(9, "textalign");
        setIndexed(10, "tooltip");
    } else if (kind == "line") {
        setIndexed(0, "x1");
        setIndexed(1, "y1");
        setIndexed(2, "x2");
        setIndexed(3, "y2");
        setIndexed(4, "xloc");
        setIndexed(5, "extend");
        setIndexed(6, "color");
        setIndexed(7, "style");
        setIndexed(8, "width");
    } else if (kind == "box") {
        setIndexed(0, "left");
        setIndexed(1, "top");
        setIndexed(2, "right");
        setIndexed(3, "bottom");
        setIndexed(4, "border_color");
        setIndexed(5, "border_width");
        setIndexed(6, "border_style");
        setIndexed(7, "extend");
        setIndexed(8, "bgcolor");
    } else if (kind == "table") {
        setIndexed(0, "position");
        setIndexed(1, "columns");
        setIndexed(2, "rows");
        setIndexed(3, "bgcolor");
        setIndexed(4, "frame_color");
        setIndexed(5, "frame_width");
        setIndexed(6, "border_color");
        setIndexed(7, "border_width");
    } else if (kind == "linefill") {
        setIndexed(0, "line1");
        setIndexed(1, "line2");
        setIndexed(2, "color");
    }
    engine.addDrawingObject(kind, object);
    return Value::object(object);
}

Value drawingObjectArg(const std::vector<Value>& pos) {
    if (pos.empty()) return Value::na();
    return pos[0];
}

Value drawingCall(Engine& engine, const std::string& name, const std::vector<Value>& pos,
                  const NamedArgs& named) {
    auto dot = name.find('.');
    std::string kind = name.substr(0, dot);
    std::string action = dot == std::string::npos ? name : name.substr(dot + 1);
    if (!isDrawingKindName(kind)) return Value::na();
    if (action == "new") return drawingNew(engine, kind, pos, named);

    Value target = drawingObjectArg(pos);
    if (target.isNa() && kind == "table" && action == "cell") {
        // table.cell(table_id, ...) always passes the table as arg 0; nothing to
        // do when the table is na.
        return Value::na();
    }
    auto object = target.isObject() ? target.asObject() : nullptr;
    if (!object || object->typeName != kind) {
        engine.runtimeError("'" + name + "' expects a " + kind + " object", {});
    }

    if (action == "delete") {
        engine.removeDrawingObject(kind, object);
        return Value::na();
    }

    auto fieldValue = [&](const char* field) {
        const Value* value = object->find(field);
        return value ? *value : Value::na();
    };
    auto setField = [&](const char* field, const Value& value) { object->set(field, value); };
    auto argValue = [&](std::size_t index, const char* name_, Value fallback = Value::na()) {
        return arg(pos, named, index, name_, fallback);
    };

    if (action == "cell") {
        int column = static_cast<int>(argValue(1, "column", Value::number(0.0)).numberOrNaN());
        int row = static_cast<int>(argValue(2, "row", Value::number(0.0)).numberOrNaN());
        Value text = argValue(3, "text", Value::string(""));
        std::string key = "cell_" + std::to_string(column) + "_" + std::to_string(row);
        setField(key.c_str(), text);
        if (named.count("bgcolor")) {
            object->set("cell_bgcolor_" + std::to_string(column) + "_" + std::to_string(row),
                        named.at("bgcolor"));
        }
        if (named.count("text_color")) {
            object->set("cell_textcolor_" + std::to_string(column) + "_" + std::to_string(row),
                        named.at("text_color"));
        }
        return Value::na();
    }
    if (action == "clear") {
        object->fields.clear();
        return Value::na();
    }

    if (action.rfind("set_", 0) == 0) {
        std::string property = action.substr(4);
        auto propertyValue = [&](const char* propertyName, std::size_t index,
                                 const char* argName) {
            setField(propertyName, argValue(index, argName));
        };
        if (property == "x") propertyValue("x", 1, "x");
        else if (property == "y") propertyValue("y", 1, "y");
        else if (property == "xy") {
            setField("x", argValue(1, "x"));
            setField("y", argValue(2, "y"));
        } else if (property == "x1") propertyValue("x1", 1, "x");
        else if (property == "y1") propertyValue("y1", 1, "y");
        else if (property == "x2") propertyValue("x2", 1, "x");
        else if (property == "y2") propertyValue("y2", 1, "y");
        else if (property == "xy1") {
            setField("x1", argValue(1, "x"));
            setField("y1", argValue(2, "y"));
        } else if (property == "xy2") {
            setField("x2", argValue(1, "x"));
            setField("y2", argValue(2, "y"));
        } else if (property == "left") propertyValue("left", 1, "left");
        else if (property == "right") propertyValue("right", 1, "right");
        else if (property == "top") propertyValue("top", 1, "top");
        else if (property == "bottom") propertyValue("bottom", 1, "bottom");
        else if (property == "lefttop") {
            setField("left", argValue(1, "left"));
            setField("top", argValue(2, "top"));
        } else if (property == "rightbottom") {
            setField("right", argValue(1, "right"));
            setField("bottom", argValue(2, "bottom"));
        } else if (property == "text") propertyValue("text", 1, "text");
        else if (property == "color") propertyValue("color", 1, "color");
        else if (property == "style") propertyValue("style", 1, "style");
        else if (property == "textcolor") propertyValue("textcolor", 1, "text_color");
        else if (property == "size") propertyValue("size", 1, "size");
        else if (property == "tooltip") propertyValue("tooltip", 1, "tooltip");
        else if (property == "xloc") propertyValue("xloc", 1, "xloc");
        else if (property == "yloc") propertyValue("yloc", 1, "yloc");
        else if (property == "border_color") propertyValue("border_color", 1, "color");
        else if (property == "border_width") propertyValue("border_width", 1, "width");
        else if (property == "border_style") propertyValue("border_style", 1, "style");
        else if (property == "bgcolor") propertyValue("bgcolor", 1, "color");
        else if (property == "frame_color") propertyValue("frame_color", 1, "color");
        else if (property == "frame_width") propertyValue("frame_width", 1, "width");
        else if (property == "extend") propertyValue("extend", 1, "extend");
        else if (property == "width") propertyValue("width", 1, "width");
        else if (property == "position") propertyValue("position", 1, "position");
        return Value::na();
    }

    if (action.rfind("get_", 0) == 0) {
        std::string property = action.substr(4);
        if (property == "rows") return fieldValue("rows");
        if (property == "columns") return fieldValue("columns");
        if (property == "width") return fieldValue("width");
        if (property == "border_width") return fieldValue("border_width");
        return fieldValue(property.c_str());
    }
    return Value::na();
}

}  // namespace

bool lookupBuiltinConstant(const std::string& name, const Engine& engine, Value& out) {
    static const std::unordered_map<std::string, std::string> colors = {
        {"color.red", "#FF0000"},       {"color.green", "#00FF00"},
        {"color.blue", "#0000FF"},      {"color.black", "#000000"},
        {"color.white", "#FFFFFF"},     {"color.gray", "#808080"},
        {"color.yellow", "#FFFF00"},    {"color.orange", "#FFA500"},
        {"color.purple", "#800080"},    {"color.aqua", "#00FFFF"},
        {"color.fuchsia", "#FF00FF"},   {"color.lime", "#00FF00"},
        {"color.navy", "#000080"},      {"color.olive", "#808000"},
        {"color.silver", "#C0C0C0"},    {"color.teal", "#008080"},
        {"color.maroon", "#800000"},
    };
    static const std::unordered_map<std::string, std::string> strings = {
        {"plot.style_line", "line"},
        {"plot.style_linebr", "linebr"},
        {"plot.style_stepline", "stepline"},
        {"plot.style_stepline_diamond", "stepline_diamond"},
        {"plot.style_histogram", "histogram"},
        {"plot.style_cross", "cross"},
        {"plot.style_area", "area"},
        {"plot.style_areabr", "areabr"},
        {"plot.style_columns", "columns"},
        {"plot.style_circles", "circles"},
        {"shape.xcross", "xcross"},
        {"shape.cross", "cross"},
        {"shape.triangleup", "triangleup"},
        {"shape.triangledown", "triangledown"},
        {"shape.flag", "flag"},
        {"shape.circle", "circle"},
        {"shape.arrowup", "arrowup"},
        {"shape.arrowdown", "arrowdown"},
        {"shape.labelup", "labelup"},
        {"shape.labeldown", "labeldown"},
        {"shape.square", "square"},
        {"shape.diamond", "diamond"},
        {"location.abovebar", "abovebar"},
        {"location.belowbar", "belowbar"},
        {"location.top", "top"},
        {"location.bottom", "bottom"},
        {"location.absolute", "absolute"},
        {"size.auto", "auto"},
        {"size.tiny", "tiny"},
        {"size.small", "small"},
        {"size.normal", "normal"},
        {"size.large", "large"},
        {"size.huge", "huge"},
        {"alert.freq_once_per_bar", "once_per_bar"},
        {"alert.freq_once_per_bar_close", "once_per_bar_close"},
        {"alert.freq_all", "all"},
        {"session.regular", "regular"},
        {"session.extended", "extended"},
        {"barmerge.gaps_off", "barmerge.gaps_off"},
        {"barmerge.gaps_on", "barmerge.gaps_on"},
        {"barmerge.lookahead_off", "barmerge.lookahead_off"},
        {"barmerge.lookahead_on", "barmerge.lookahead_on"},
        {"xloc.bar_index", "bar_index"},
        {"xloc.bar_time", "bar_time"},
        {"yloc.price", "price"},
        {"yloc.abovebar", "abovebar"},
        {"yloc.belowbar", "belowbar"},
        {"extend.none", "none"},
        {"extend.left", "left"},
        {"extend.right", "right"},
        {"extend.both", "both"},
        {"text.align_left", "align_left"},
        {"text.align_center", "align_center"},
        {"text.align_right", "align_right"},
        {"text.align_top", "align_top"},
        {"text.align_bottom", "align_bottom"},
        {"position.top_left", "top_left"},
        {"position.top_center", "top_center"},
        {"position.top_right", "top_right"},
        {"position.middle_left", "middle_left"},
        {"position.middle_center", "middle_center"},
        {"position.middle_right", "middle_right"},
        {"position.bottom_left", "bottom_left"},
        {"position.bottom_center", "bottom_center"},
        {"position.bottom_right", "bottom_right"},
        {"label.style_none", "style_none"},
        {"label.style_label_up", "label_up"},
        {"label.style_label_down", "label_down"},
        {"label.style_label_left", "label_left"},
        {"label.style_label_right", "label_right"},
        {"label.style_label_center", "label_center"},
        {"line.style_solid", "solid"},
        {"line.style_dotted", "dotted"},
        {"line.style_dashed", "dashed"},
        {"line.style_arrow_left", "arrow_left"},
        {"line.style_arrow_right", "arrow_right"},
        {"line.style_arrow_both", "arrow_both"},
        {"box.style_solid", "solid"},
        {"box.style_dotted", "dotted"},
        {"box.style_dashed", "dashed"},
    };

    auto stringIt = strings.find(name);
    if (stringIt != strings.end()) {
        out = Value::string(stringIt->second);
        return true;
    }
    auto colorIt = colors.find(name);
    if (colorIt != colors.end()) {
        out = Value::color(colorIt->second);
        return true;
    }

    if (name == "math.pi") { out = Value::number(3.14159265358979323846); return true; }
    if (name == "math.e") { out = Value::number(2.71828182845904523536); return true; }
    if (name == "math.phi") { out = Value::number(1.61803398874989484820); return true; }

    if (name == "ta.tr") {
        const Bar& bar = engine.currentBar();
        double tr = bar.high - bar.low;
        if (engine.barIndex() > 0) {
            const Bar& prev = engine.bars()[static_cast<std::size_t>(engine.barIndex() - 1)];
            tr = std::max(tr, std::fabs(bar.high - prev.close));
            tr = std::max(tr, std::fabs(bar.low - prev.close));
        }
        out = Value::number(tr);
        return true;
    }

    if (name.rfind("barstate.", 0) == 0) {
        std::string what = name.substr(9);
        if (what == "isfirst") { out = Value::boolean(engine.barIndex() == 0); return true; }
        if (what == "islast" || what == "islastconfirmedhistory") {
            out = Value::boolean(engine.isLastBar());
            return true;
        }
        if (what == "isnew") { out = Value::boolean(true); return true; }
        if (what == "isconfirmed" || what == "ishistory") {
            out = Value::boolean(true);
            return true;
        }
        if (what == "isrealtime") { out = Value::boolean(false); return true; }
    }

    if (name == "syminfo.tickerid" || name == "syminfo.ticker") {
        out = Value::string(engine.options().symbol);
        return true;
    }
    if (name == "syminfo.currency") {
        out = Value::string("USD");
        return true;
    }
    if (name == "syminfo.mintick") {
        out = Value::number(0.01);
        return true;
    }
    if (name == "syminfo.root") {
        out = Value::string(engine.options().symbol);
        return true;
    }
    if (name == "syminfo.period") {
        out = Value::string(engine.options().timeframe);
        return true;
    }
    if (name == "timeframe.period") {
        out = Value::string(engine.options().timeframe);
        return true;
    }
    if (name == "timeframe.multiplier") {
        try {
            out = Value::number(std::stod(engine.options().timeframe));
        } catch (...) {
            out = Value::number(1.0);
        }
        return true;
    }
    if (name == "timeframe.isdaily") {
        out = Value::boolean(engine.options().timeframe == "D" ||
                             engine.options().timeframe == "1D");
        return true;
    }
    if (name == "timeframe.isweekly") {
        out = Value::boolean(engine.options().timeframe == "W" ||
                             engine.options().timeframe == "1W");
        return true;
    }
    if (name == "timeframe.ismonthly") {
        out = Value::boolean(engine.options().timeframe == "M" ||
                             engine.options().timeframe == "1M");
        return true;
    }
    if (name == "timeframe.isintraday") {
        out = Value::boolean(engine.options().timeframe != "D" && engine.options().timeframe != "W" &&
                             engine.options().timeframe != "M");
        return true;
    }
    if (name.rfind("strategy.", 0) == 0) {
        out = Value::boolean(false);
        return true;
    }

    return false;
}

bool isBuiltinFunction(std::string_view name) {
    static const std::unordered_set<std::string> functions = {
        "ta.sma", "ta.ema", "ta.rma", "ta.wma", "ta.rsi", "ta.atr", "ta.crossover",
        "ta.crossunder", "ta.change", "ta.mom", "ta.roc", "ta.highest", "ta.lowest",
        "ta.stdev", "ta.variance", "ta.dev", "ta.cum", "ta.barssince", "ta.valuewhen",
        "ta.tr", "ta.median", "ta.range", "ta.percentrank",
        "ta.vwap", "ta.macd", "ta.bb", "ta.bbw", "ta.stoch", "ta.cci", "ta.dmi",
        "ta.supertrend", "ta.sar", "ta.alma", "ta.hma", "ta.vwma", "ta.swma",
        "ta.linreg", "ta.correlation", "ta.pivothigh", "ta.pivotlow", "ta.cross",
        "ta.rising", "ta.falling", "ta.highestbars", "ta.lowestbars", "ta.mfi",
        "ta.obv", "ta.cmo", "ta.tsi", "ta.wpr", "ta.cog", "ta.kc", "ta.kcw",
        "ta.percentile_linear_interpolation", "ta.percentile_nearest_rank",
        "math.abs", "math.sqrt", "math.pow", "math.round", "math.floor", "math.ceil",
        "math.min", "math.max", "math.sum", "math.avg", "math.sign", "math.log",
        "math.log10", "math.exp", "math.sin", "math.cos", "math.tan", "math.asin",
        "math.acos", "math.atan", "math.atan2", "math.todegrees", "math.toradians",
        "math.degrees", "math.radians", "math.random", "math.rand", "math.isfinite",
        "math.isnan", "math.isinf",
        "array.new", "array.from", "array.push", "array.pop", "array.get", "array.set",
        "array.size", "array.remove", "array.insert", "array.shift", "array.unshift",
        "array.clear", "array.includes", "array.indexof", "array.lastindexof",
        "array.slice", "array.sum", "array.avg", "array.min", "array.max",
        "array.stdev", "array.copy", "array.reverse", "array.sort", "array.concat",
        "array.join", "array.fill",
        "str.tostring", "str.tonumber", "str.length", "str.substring", "str.contains",
        "str.startswith", "str.endswith", "str.replace", "str.replace_all", "str.upper",
        "str.lower", "str.trim", "str.repeat", "str.split", "str.format", "str.char_at",
        "color.new", "color.rgb",
        "plot", "plotshape", "plotchar", "plotcandle", "plotbar", "bgcolor", "hline",
        "fill", "alert", "alertcondition",
        "input.int", "input.float", "input.bool", "input.string", "input.color",
        "input.source", "input.timeframe", "input.symbol", "input.session", "input.time",
        "input.price", "input.text_area",
        "nz", "na", "fixnan", "runtime.error", "request.security",
        "year", "month", "dayofmonth", "hour", "minute", "second", "dayofweek",
    };
    if (functions.count(std::string(name)) != 0) return true;
    return name.rfind("label.", 0) == 0 || name.rfind("line.", 0) == 0 ||
           name.rfind("box.", 0) == 0 || name.rfind("table.", 0) == 0 ||
           name.rfind("linefill.", 0) == 0;
}

Value invokeBuiltin(Engine& engine, const std::string& name, const Expr& call,
                    const std::vector<Value>& pos, const NamedArgs& named) {
    if (name.rfind("label.", 0) == 0 || name.rfind("line.", 0) == 0 ||
        name.rfind("box.", 0) == 0 || name.rfind("table.", 0) == 0 ||
        name.rfind("linefill.", 0) == 0) {
        return drawingCall(engine, name, pos, named);
    }
    if (name == "ta.macd") return taMacd(engine, call, pos, named);
    if (name == "ta.bb") return taBollinger(engine, call, pos, named, false);
    if (name == "ta.bbw") return taBollinger(engine, call, pos, named, true);
    if (name == "ta.stoch") return taStoch(engine, call, pos, named);
    if (name == "ta.cci") return taCci(engine, call, pos, named);
    if (name == "ta.dmi") return taDmi(engine, call, pos, named);
    if (name == "ta.supertrend") return taSupertrend(engine, call, pos, named);
    if (name == "ta.sar") return taSar(engine, call, pos, named);
    if (name == "ta.alma") return taAlma(engine, call, pos, named);
    if (name == "ta.hma") return taHma(engine, call, pos, named);
    if (name == "ta.vwma") return taVwma(engine, call, pos, named);
    if (name == "ta.swma") return taSwma(engine, call, pos, named);
    if (name == "ta.linreg") return taLinreg(engine, call, pos, named);
    if (name == "ta.correlation") return taCorrelation(engine, call, pos, named);
    if (name == "ta.pivothigh") return pivotValue(engine, call, pos, named, true);
    if (name == "ta.pivotlow") return pivotValue(engine, call, pos, named, false);
    if (name == "ta.cross") return taCross(engine, call, pos, named);
    if (name == "ta.rising") return taRisingFalling(engine, call, pos, named, true);
    if (name == "ta.falling") return taRisingFalling(engine, call, pos, named, false);
    if (name == "ta.highestbars") return taExtremeBars(engine, call, pos, named, true);
    if (name == "ta.lowestbars") return taExtremeBars(engine, call, pos, named, false);
    if (name == "ta.mfi") return taMfi(engine, call, pos, named);
    if (name == "ta.obv") return taObv(engine, call, pos, named);
    if (name == "ta.cmo") return taCmo(engine, call, pos, named);
    if (name == "ta.tsi") return taTsi(engine, call, pos, named);
    if (name == "ta.wpr") return taWpr(engine, call, pos, named);
    if (name == "ta.cog") return taCog(engine, call, pos, named);
    if (name == "ta.kc") return taKeltner(engine, call, pos, named, false);
    if (name == "ta.kcw") return taKeltner(engine, call, pos, named, true);
    if (name == "ta.percentile_linear_interpolation") {
        return taPercentile(engine, call, pos, named, true);
    }
    if (name == "ta.percentile_nearest_rank") {
        return taPercentile(engine, call, pos, named, false);
    }
    if (name == "ta.vwap") return taVwap(engine, call, pos, named);
    if (name == "ta.sma") return taSma(engine, call, pos, named);
    if (name == "ta.ema") return taEmaImpl(engine, call, pos, named, false);
    if (name == "ta.rma") return taEmaImpl(engine, call, pos, named, true);
    if (name == "ta.wma") return taWma(engine, call, pos, named);
    if (name == "ta.rsi") return taRsi(engine, call, pos, named);
    if (name == "ta.atr") return taAtr(engine, call, pos, named);
    if (name == "ta.crossover") return taCrossover(engine, call, pos, named, false);
    if (name == "ta.crossunder") return taCrossover(engine, call, pos, named, true);
    if (name == "ta.change" || name == "ta.mom") return taChange(engine, call, pos, named);
    if (name == "ta.roc") return taRoc(engine, call, pos, named);
    if (name == "ta.highest") return taHighestLowest(engine, call, pos, named, true);
    if (name == "ta.lowest") return taHighestLowest(engine, call, pos, named, false);
    if (name == "ta.stdev") return taStdev(engine, call, pos, named, false);
    if (name == "ta.variance") return taStdev(engine, call, pos, named, true);
    if (name == "ta.dev") return taDev(engine, call, pos, named);
    if (name == "ta.cum") return taCum(engine, call, pos, named);
    if (name == "ta.barssince") return taBarssince(engine, call, pos, named);
    if (name == "ta.valuewhen") return taValuewhen(engine, call, pos, named);
    if (name == "ta.tr") return taTr(engine, pos, named);
    if (name == "ta.median") return taMedian(engine, call, pos, named);
    if (name == "ta.range") {
        const Bar& bar = engine.currentBar();
        return numberValue(bar.high - bar.low);
    }
    if (name == "ta.percentrank") {
        Value source = arg(pos, named, 0, "source");
        int length = intArg(pos, named, 1, "length", 14);
        if (length <= 0) return Value::na();
        CallState& st = engine.callState(call);
        st.window.push_back(source);
        while (static_cast<int>(st.window.size()) > length) st.window.pop_front();
        if (static_cast<int>(st.window.size()) < length || !allNumbers(st.window)) {
            return Value::na();
        }
        int less = 0;
        for (const auto& v : st.window) {
            if (v.asNumber() < source.asNumber()) ++less;
        }
        return numberValue(100.0 * static_cast<double>(less) /
                           static_cast<double>(st.window.size() - 1));
    }

    if (name == "math.abs") return mathUnary(pos, named, std::fabs);
    if (name == "math.sqrt") return mathUnary(pos, named, std::sqrt);
    if (name == "math.floor") return mathUnary(pos, named, std::floor);
    if (name == "math.ceil") return mathUnary(pos, named, std::ceil);
    if (name == "math.log") return mathUnary(pos, named, std::log);
    if (name == "math.log10") return mathUnary(pos, named, std::log10);
    if (name == "math.exp") return mathUnary(pos, named, std::exp);
    if (name == "math.sin") return mathUnary(pos, named, std::sin);
    if (name == "math.cos") return mathUnary(pos, named, std::cos);
    if (name == "math.tan") return mathUnary(pos, named, std::tan);
    if (name == "math.asin") return mathUnary(pos, named, std::asin);
    if (name == "math.acos") return mathUnary(pos, named, std::acos);
    if (name == "math.atan") return mathUnary(pos, named, std::atan);
    if (name == "math.todegrees" || name == "math.degrees") {
        double v = numberArg(pos, named, 0, "radians", kNaN);
        if (std::isnan(v)) return Value::na();
        return numberValue(v * 180.0 / 3.14159265358979323846);
    }
    if (name == "math.toradians" || name == "math.radians") {
        double v = numberArg(pos, named, 0, "degrees", kNaN);
        if (std::isnan(v)) return Value::na();
        return numberValue(v * 3.14159265358979323846 / 180.0);
    }
    if (name == "math.pow") {
        double a = numberArg(pos, named, 0, "base", kNaN);
        double b = numberArg(pos, named, 1, "exponent", kNaN);
        if (std::isnan(a) || std::isnan(b)) return Value::na();
        return numberValue(std::pow(a, b));
    }
    if (name == "math.atan2") {
        double y = numberArg(pos, named, 0, "y", kNaN);
        double x = numberArg(pos, named, 1, "x", kNaN);
        if (std::isnan(x) || std::isnan(y)) return Value::na();
        return numberValue(std::atan2(y, x));
    }
    if (name == "math.min") return mathMinMax(pos, named, false);
    if (name == "math.max") return mathMinMax(pos, named, true);
    if (name == "math.sum") return mathSum(engine, call, pos, named);
    if (name == "math.avg") {
        if (pos.empty()) return Value::na();
        double sum = 0.0;
        for (const auto& v : pos) {
            if (!v.isNumber()) return Value::na();
            sum += v.asNumber();
        }
        return numberValue(sum / static_cast<double>(pos.size()));
    }
    if (name == "math.round") return mathRound(pos, named);
    if (name == "math.sign") {
        double v = numberArg(pos, named, 0, "number", kNaN);
        if (std::isnan(v)) return Value::na();
        return Value::number(v > 0 ? 1.0 : (v < 0 ? -1.0 : 0.0));
    }
    if (name == "math.isfinite") {
        double v = numberArg(pos, named, 0, "number", kNaN);
        return Value::boolean(!std::isnan(v) && !std::isinf(v));
    }
    if (name == "math.isnan") {
        double v = numberArg(pos, named, 0, "number", kNaN);
        return Value::boolean(std::isnan(v));
    }
    if (name == "math.isinf") {
        double v = numberArg(pos, named, 0, "number", kNaN);
        return Value::boolean(std::isinf(v));
    }
    if (name == "math.random" || name == "math.rand") {
        double lo = numberArg(pos, named, 0, "min", 0.0);
        double hi = numberArg(pos, named, 1, "max", 1.0);
        if (std::isnan(lo) || std::isnan(hi)) return Value::na();
        double unit = static_cast<double>(std::rand()) / static_cast<double>(RAND_MAX);
        return Value::number(lo + unit * (hi - lo));
    }

    if (name == "array.new") return arrayNew(pos, named);
    if (name == "array.from") return Value::makeArray(pos);
    if (name == "array.push") return arrayPush(pos);
    if (name == "array.pop") return arrayPop(pos);
    if (name == "array.shift") return arrayShift(pos);
    if (name == "array.unshift") return arrayUnshift(pos);
    if (name == "array.get") return arrayGet(pos);
    if (name == "array.set") return arraySet(pos);
    if (name == "array.insert") return arrayInsert(pos);
    if (name == "array.remove") return arrayRemove(pos);
    if (name == "array.clear") return arrayClear(pos);
    if (name == "array.size") {
        auto arr = pos.empty() ? nullptr : arrayFrom(pos[0]);
        return arr ? Value::number(static_cast<double>(arr->items.size())) : Value::na();
    }
    if (name == "array.includes") return arrayIncludes(pos);
    if (name == "array.indexof") return arrayIndexOf(pos, false);
    if (name == "array.lastindexof") return arrayIndexOf(pos, true);
    if (name == "array.slice") return arraySlice(pos);
    if (name == "array.sum") return arrayAggregate(pos, "sum");
    if (name == "array.avg") return arrayAggregate(pos, "avg");
    if (name == "array.min") return arrayAggregate(pos, "min");
    if (name == "array.max") return arrayAggregate(pos, "max");
    if (name == "array.stdev") return arrayAggregate(pos, "stdev");
    if (name == "array.copy") return arrayCopy(pos);
    if (name == "array.reverse") return arrayReverse(pos);
    if (name == "array.sort") return arraySort(pos, named);
    if (name == "array.concat") return arrayConcat(pos);
    if (name == "array.join") return arrayJoin(pos);
    if (name == "array.fill") {
        if (pos.size() < 2) return Value::na();
        auto arr = arrayFrom(pos[0]);
        if (arr) {
            for (auto& item : arr->items) item = pos[1];
        }
        return Value::na();
    }

    if (name == "str.tostring") return strToString(pos, named);
    if (name == "str.tonumber") {
        std::string s = stringArg(pos, named, 0, "string");
        try {
            return Value::number(std::stod(s));
        } catch (...) {
            return Value::na();
        }
    }
    if (name == "str.length") {
        return Value::number(static_cast<double>(stringArg(pos, named, 0, "string").size()));
    }
    if (name == "str.substring") return strSubstring(pos);
    if (name == "str.contains") {
        return Value::boolean(stringArg(pos, named, 0, "source")
                                  .find(stringArg(pos, named, 1, "str")) != std::string::npos);
    }
    if (name == "str.startswith") {
        const std::string s = stringArg(pos, named, 0, "source");
        const std::string p = stringArg(pos, named, 1, "prefix");
        return Value::boolean(s.rfind(p, 0) == 0);
    }
    if (name == "str.endswith") {
        const std::string s = stringArg(pos, named, 0, "source");
        const std::string p = stringArg(pos, named, 1, "suffix");
        return Value::boolean(s.size() >= p.size() &&
                              s.compare(s.size() - p.size(), p.size(), p) == 0);
    }
    if (name == "str.replace") return strReplace(pos, false);
    if (name == "str.replace_all") return strReplace(pos, true);
    if (name == "str.upper") {
        std::string s = stringArg(pos, named, 0, "source");
        std::transform(s.begin(), s.end(), s.begin(),
                       [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
        return Value::string(s);
    }
    if (name == "str.lower") {
        std::string s = stringArg(pos, named, 0, "source");
        std::transform(s.begin(), s.end(), s.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return Value::string(s);
    }
    if (name == "str.trim") {
        std::string s = stringArg(pos, named, 0, "source");
        auto begin = s.find_first_not_of(" \t\r\n");
        auto end = s.find_last_not_of(" \t\r\n");
        if (begin == std::string::npos) return Value::string("");
        return Value::string(s.substr(begin, end - begin + 1));
    }
    if (name == "str.repeat") {
        std::string s = stringArg(pos, named, 0, "source");
        int count = intArg(pos, named, 1, "repeat", 1);
        std::string out;
        for (int i = 0; i < std::max(0, count); ++i) out += s;
        return Value::string(out);
    }
    if (name == "str.split") return strSplit(pos);
    if (name == "str.format") return strFormat(pos);
    if (name == "str.char_at") {
        std::string s = stringArg(pos, named, 0, "source");
        int index = intArg(pos, named, 1, "index", 0);
        if (index < 0 || static_cast<std::size_t>(index) >= s.size()) return Value::string("");
        return Value::string(std::string(1, s[static_cast<std::size_t>(index)]));
    }

    if (name == "color.new") return colorNew(pos, named);
    if (name == "color.rgb") return colorRgb(pos, named);

    if (name == "plot") return plot(engine, call, pos, named);
    if (name == "plotshape") return plotShape(engine, call, pos, named);
    if (name == "plotchar") return plotChar(engine, call, pos, named);
    if (name == "plotcandle" || name == "plotbar") return plotCandle(engine, call, pos, named);
    if (name == "bgcolor") return bgcolor(engine, call, pos, named);
    if (name == "hline") return hline(engine, call, pos, named);
    if (name == "fill") return fillPlot(engine, call, pos, named);
    if (name == "alert") return alertFn(engine, pos, named);
    if (name == "alertcondition") return alertCondition(engine, pos, named);

    if (name.rfind("input.", 0) == 0) return inputValue(engine, name, call, pos, named);

    if (name == "na") {
        if (pos.empty()) return Value::boolean(true);
        return Value::boolean(pos[0].isNa());
    }
    if (name == "nz") {
        Value v = arg(pos, named, 0, "source");
        if (!v.isNa()) return v;
        return arg(pos, named, 1, "replacement", Value::number(0.0));
    }
    if (name == "fixnan") {
        Value v = arg(pos, named, 0, "source");
        if (!v.isNa()) {
            engine.callState(call).v1 = v;
            return v;
        }
        return engine.callState(call).v1;
    }
    if (name == "runtime.error") {
        engine.runtimeError(stringArg(pos, named, 0, "message", "runtime error"), call.loc);
    }
    if (name == "request.security") {
        return arg(pos, named, 2, "expression");
    }
    if (name == "year") return timeFn(engine, pos, named, "year");
    if (name == "month") return timeFn(engine, pos, named, "month");
    if (name == "dayofmonth") return timeFn(engine, pos, named, "dayofmonth");
    if (name == "hour") return timeFn(engine, pos, named, "hour");
    if (name == "minute") return timeFn(engine, pos, named, "minute");
    if (name == "second") return timeFn(engine, pos, named, "second");
    if (name == "dayofweek") return timeFn(engine, pos, named, "dayofweek");

    engine.runtimeError("builtin '" + name + "' is not implemented", call.loc);
}

}  // namespace pine
