#include "pine/engine.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <sstream>
#include <utility>

#include "pine/builtins.hpp"

namespace pine {
namespace {

struct BreakSignal {};
struct ContinueSignal {};

struct RuntimeError {
    std::string message;
    SourceLoc loc;
};

Value applyBinaryOp(std::string_view op, const Value& a, const Value& b) {
    if (op == "+") return binaryAdd(a, b);
    if (op == "-") return binarySubtract(a, b);
    if (op == "*") return binaryMultiply(a, b);
    if (op == "/") return binaryDivide(a, b);
    if (op == "%") return binaryModulo(a, b);
    if (op == "==") return binaryEqual(a, b, false);
    if (op == "!=") return binaryEqual(a, b, true);
    if (op == "<" || op == ">" || op == "<=" || op == ">=") return binaryCompare(a, b, op);
    return Value::na();
}

bool isNamespaceName(std::string_view name) {
    return name == "ta" || name == "math" || name == "array" || name == "map" || name == "str" ||
           name == "color" || name == "plot" || name == "input" || name == "barstate" ||
           name == "syminfo" || name == "timeframe" || name == "strategy" || name == "request" ||
           name == "runtime" || name == "chart" || name == "label" || name == "line" ||
           name == "box" || name == "table" || name == "linefill" || name == "alert" ||
           name == "session" || name == "time";
}

bool isDrawingNamespace(std::string_view name) {
    return name == "label" || name == "line" || name == "box" || name == "table" ||
           name == "linefill";
}

void ensureSize(std::vector<Value>& history, std::size_t index) {
    if (history.size() <= index) history.resize(index + 1);
}

Value timeComponentValue(std::int64_t epoch, std::string_view name) {
    const UtcDateTime time = utcDateTime(epoch);
    if (name == "year") return Value::number(time.year);
    if (name == "month") return Value::number(time.month);
    if (name == "dayofmonth") return Value::number(time.day);
    if (name == "hour") return Value::number(time.hour);
    if (name == "minute") return Value::number(time.minute);
    if (name == "second") return Value::number(time.second);
    if (name == "dayofweek") return Value::number(time.weekday + 1);
    return Value::na();
}

bool isTimeComponent(std::string_view name) {
    return name == "year" || name == "month" || name == "dayofmonth" || name == "hour" ||
           name == "minute" || name == "second" || name == "dayofweek";
}

}  // namespace

Engine::Engine(std::shared_ptr<Program> program, EngineOptions options)
    : program_(std::move(program)), options_(std::move(options)) {
    if (!program_) {
        program_ = std::make_shared<Program>();
    }
}

Engine::~Engine() = default;

void Engine::reset() {
    diagnostics_.clear();
    bars_.clear();
    currentIndex_ = 0;
    hasCurrentBar_ = false;
    stopped_ = false;
    globals_.clear();
    globalOrder_.clear();
    scopes_.clear();
    nodeHistory_.clear();
    callStates_.clear();
    functionStates_.clear();
    onceDone_.clear();
    drawings_.clear();
    expressionResults_.clear();
    if (!expressionRoot_) securityDepth_ = 0;
    plots_.clear();
    plotIndices_.clear();
    alerts_.clear();
    plotCounter_ = 0;
    callDepth_ = 0;
    currentFunction_ = nullptr;
}

void Engine::run(const std::vector<Bar>& bars) {
    reset();
    bars_ = bars;
    for (std::size_t i = 0; i < bars_.size(); ++i) {
        currentIndex_ = i;
        hasCurrentBar_ = true;
        executeCurrentBar();
        if (stopped_) break;
    }
}

void Engine::runBar(const Bar& bar) {
    if (stopped_) return;
    bars_.push_back(bar);
    currentIndex_ = bars_.size() - 1;
    hasCurrentBar_ = true;
    executeCurrentBar();
}

void Engine::executeCurrentBar() {
    try {
        if (expressionRoot_) {
            expressionResults_.push_back(eval(*expressionRoot_));
        } else {
            (void)executeStatements(program_->statements);
        }
    } catch (const RuntimeError& e) {
        diagnostics_.error(e.message, e.loc, program_->filename);
        stopped_ = true;
    } catch (const BreakSignal&) {
        diagnostics_.error("'break' used outside a loop", {}, program_->filename);
        stopped_ = true;
    } catch (const ContinueSignal&) {
        diagnostics_.error("'continue' used outside a loop", {}, program_->filename);
        stopped_ = true;
    } catch (const std::exception& e) {
        diagnostics_.error(std::string("runtime error: ") + e.what(), {}, program_->filename);
        stopped_ = true;
    }

    recordGlobalsAtBar();
}

const Bar& Engine::currentBar() const {
    static const Bar empty;
    if (!hasCurrentBar_ || bars_.empty()) return empty;
    if (currentIndex_ < bars_.size()) return bars_[currentIndex_];
    return bars_.back();
}

bool Engine::isLastBar() const {
    return !bars_.empty() && currentIndex_ + 1 >= bars_.size();
}

bool Engine::hasGlobal(const std::string& name) const {
    return globals_.find(name) != globals_.end();
}

Value Engine::getGlobal(const std::string& name) const {
    auto it = globals_.find(name);
    if (it == globals_.end() || !it->second) return Value::na();
    return it->second->value;
}

Value Engine::getGlobalAt(const std::string& name, int bar) const {
    auto it = globals_.find(name);
    if (it == globals_.end() || !it->second) return Value::na();
    if (bar < 0 || static_cast<std::size_t>(bar) >= it->second->history.size()) return Value::na();
    return it->second->history[static_cast<std::size_t>(bar)];
}

CallState& Engine::callState(const Expr& call, std::string key) {
    auto& slot = callStates_[&call];
    auto it = slot.find(key);
    if (it == slot.end()) {
        auto state = std::make_shared<CallState>();
        it = slot.emplace(std::move(key), std::move(state)).first;
    }
    return *it->second;
}

void Engine::recordPlot(PlotRecord record, const Expr& call) {
    record.barIndex = static_cast<std::size_t>(std::max(0, barIndex()));
    const auto [it, inserted] = plotIndices_.try_emplace(&call, plotCounter_);
    if (inserted) ++plotCounter_;
    record.plotIndex = it->second;
    plots_.push_back(std::move(record));
}

void Engine::recordAlert(AlertRecord record) {
    record.barIndex = static_cast<std::size_t>(std::max(0, barIndex()));
    alerts_.push_back(std::move(record));
}

void Engine::error(std::string message, SourceLoc loc) {
    diagnostics_.error(std::move(message), loc, program_->filename);
}

void Engine::runtimeError(std::string message, SourceLoc loc) {
    throw RuntimeError{std::move(message), loc};
}

bool Engine::isBuiltinSeriesName(std::string_view name) const {
    return name == "open" || name == "high" || name == "low" || name == "close" ||
           name == "volume" || name == "time" || name == "bar_index" || name == "hl2" ||
           name == "hlc3" || name == "ohlc4" || name == "buy_volume" ||
           name == "sell_volume" || name == "delta" || name == "delta_percent";
}

Value Engine::builtinBarValue(std::string_view name, int barIndex) const {
    if (barIndex < 0 || static_cast<std::size_t>(barIndex) >= bars_.size()) return Value::na();
    const Bar& b = bars_[static_cast<std::size_t>(barIndex)];
    if (name == "open") return Value::number(b.open);
    if (name == "high") return Value::number(b.high);
    if (name == "low") return Value::number(b.low);
    if (name == "close") return Value::number(b.close);
    if (name == "volume") return Value::number(b.volume);
    if (name == "buy_volume") return Value::number(b.buy_volume);
    if (name == "sell_volume") return Value::number(b.sell_volume);
    if (name == "delta") return Value::number(b.delta);
    if (name == "delta_percent") return Value::number(b.delta_percent);
    if (name == "time") return Value::number(static_cast<double>(b.time));
    if (name == "bar_index") return Value::number(static_cast<double>(barIndex));
    if (name == "hl2") return Value::number((b.high + b.low) * 0.5);
    if (name == "hlc3") return Value::number((b.high + b.low + b.close) / 3.0);
    if (name == "ohlc4") return Value::number((b.open + b.high + b.low + b.close) * 0.25);
    return Value::na();
}

Value Engine::seriesAt(const Expr& base, int offset) {
    if (offset <= 0) return Value::na();
    if (currentIndex_ < static_cast<std::size_t>(offset)) return Value::na();
    const std::size_t target = currentIndex_ - static_cast<std::size_t>(offset);

    if (base.kind == ExprKind::Identifier) {
        if (isBuiltinSeriesName(base.text)) {
            return builtinBarValue(base.text, static_cast<int>(target));
        }
        auto it = globals_.find(base.text);
        if (it != globals_.end() && it->second) {
            auto& h = it->second->history;
            if (target < h.size()) return h[target];
        }
    }

    auto it = nodeHistory_.find(&base);
    if (it != nodeHistory_.end() && target < it->second.size()) return it->second[target];
    return Value::na();
}

Value Engine::lookupInput(const std::string& key, const Value& fallback) const {
    auto it = options_.inputs.find(key);
    return it == options_.inputs.end() ? fallback : it->second;
}

// ---- drawing objects ---------------------------------------------------

const std::vector<Engine::ObjectPtr>& Engine::labels() const { return drawingObjects("label"); }
const std::vector<Engine::ObjectPtr>& Engine::lines() const { return drawingObjects("line"); }
const std::vector<Engine::ObjectPtr>& Engine::boxes() const { return drawingObjects("box"); }
const std::vector<Engine::ObjectPtr>& Engine::tables() const { return drawingObjects("table"); }
const std::vector<Engine::ObjectPtr>& Engine::linefills() const {
    return drawingObjects("linefill");
}

const std::vector<Engine::ObjectPtr>& Engine::drawingObjects(std::string_view kind) const {
    static const std::vector<ObjectPtr> empty;
    auto it = drawings_.find(std::string(kind));
    return it == drawings_.end() ? empty : it->second;
}

void Engine::addDrawingObject(const std::string& kind, ObjectPtr object) {
    if (!object) return;
    drawings_[kind].push_back(std::move(object));
}

bool Engine::removeDrawingObject(const std::string& kind, const ObjectPtr& object) {
    auto it = drawings_.find(kind);
    if (it == drawings_.end() || !object) return false;
    auto& list = it->second;
    auto found = std::find(list.begin(), list.end(), object);
    if (found == list.end()) return false;
    list.erase(found);
    return true;
}

namespace {

struct TimeframeSpec {
    enum class Unit { Second, Minute, Day, Week, Month } unit = Unit::Minute;
    int multiplier = 1;
    bool valid = false;
};

TimeframeSpec parseTimeframe(const std::string& raw) {
    TimeframeSpec spec;
    std::string text;
    for (char c : raw) {
        if (c != ' ' && c != '\t') text.push_back(c);
    }
    if (text.empty()) return spec;
    std::size_t index = 0;
    int multiplier = 0;
    while (index < text.size() && text[index] >= '0' && text[index] <= '9') {
        multiplier = multiplier * 10 + (text[index] - '0');
        ++index;
    }
    if (multiplier <= 0) multiplier = 1;
    std::string suffix = text.substr(index);
    for (char& c : suffix) {
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    }
    if (suffix.empty()) {
        spec.unit = TimeframeSpec::Unit::Minute;
    } else if (suffix == "S") {
        spec.unit = TimeframeSpec::Unit::Second;
    } else if (suffix == "M") {
        spec.unit = TimeframeSpec::Unit::Month;
    } else if (suffix == "H") {
        spec.unit = TimeframeSpec::Unit::Minute;
        multiplier *= 60;
    } else if (suffix == "D") {
        spec.unit = TimeframeSpec::Unit::Day;
    } else if (suffix == "W") {
        spec.unit = TimeframeSpec::Unit::Week;
    } else if (suffix == "MO") {
        spec.unit = TimeframeSpec::Unit::Month;
    } else {
        return spec;
    }
    spec.multiplier = multiplier;
    spec.valid = true;
    return spec;
}

std::int64_t timeframeBucket(std::int64_t epoch, const TimeframeSpec& spec) {
    switch (spec.unit) {
        case TimeframeSpec::Unit::Second: {
            std::int64_t step = static_cast<std::int64_t>(spec.multiplier);
            return epoch / step;
        }
        case TimeframeSpec::Unit::Minute: {
            std::int64_t step = static_cast<std::int64_t>(spec.multiplier) * 60;
            return epoch / step;
        }
        case TimeframeSpec::Unit::Day: {
            std::int64_t step = static_cast<std::int64_t>(spec.multiplier) * 86400;
            return epoch / step;
        }
        case TimeframeSpec::Unit::Week: {
            std::int64_t step = static_cast<std::int64_t>(spec.multiplier) * 604800;
            return (epoch + 3 * 86400) / step;
        }
        case TimeframeSpec::Unit::Month: {
            const UtcDateTime date = utcDateTime(epoch);
            std::int64_t months = static_cast<std::int64_t>(date.year) * 12 +
                                  static_cast<std::int64_t>(date.month - 1);
            return months / static_cast<std::int64_t>(spec.multiplier);
        }
    }
    return epoch / 60;
}

std::vector<Bar> resampleBars(const std::vector<Bar>& bars, const TimeframeSpec& spec,
                              std::vector<std::int64_t>& buckets) {
    std::vector<Bar> out;
    buckets.clear();
    std::int64_t currentBucket = 0;
    for (const Bar& bar : bars) {
        std::int64_t bucket = timeframeBucket(bar.time, spec);
        if (out.empty() || bucket != currentBucket) {
            currentBucket = bucket;
            Bar aggregate;
            aggregate.open = bar.open;
            aggregate.high = bar.high;
            aggregate.low = bar.low;
            aggregate.close = bar.close;
            aggregate.volume = bar.volume;
            aggregate.time = bar.time;
            out.push_back(aggregate);
            buckets.push_back(bucket);
        } else {
            Bar& aggregate = out.back();
            aggregate.high = std::max(aggregate.high, bar.high);
            aggregate.low = std::min(aggregate.low, bar.low);
            aggregate.close = bar.close;
            aggregate.volume += bar.volume;
        }
    }
    return out;
}

}  // namespace

std::vector<Value> Engine::evaluateExpressionOverBars(const Expr& expr,
                                                      const std::vector<Bar>& bars,
                                                      const std::string& timeframe) {
    Engine nested(program_, options_);
    nested.expressionRoot_ = &expr;
    nested.securityDepth_ = securityDepth_ + 1;
    if (!timeframe.empty()) nested.options_.timeframe = timeframe;
    nested.run(bars);
    if (nested.hasErrors() && !nested.diagnostics().all().empty()) {
        runtimeError(nested.diagnostics().all().front().message, expr.loc);
    }
    return nested.expressionResults_;
}

Value Engine::evalRequestSecurity(const Expr& expr) {
    auto findValue = [&](std::size_t index, const char* name) -> Value {
        for (const auto& a : expr.args) {
            if (a.name == name && a.value) return eval(*a.value);
        }
        std::size_t seen = 0;
        for (const auto& a : expr.args) {
            if (!a.name.empty()) continue;
            if (seen++ == index && a.value) return eval(*a.value);
        }
        return Value::na();
    };
    auto findExpr = [&](std::size_t index, const char* name) -> const Expr* {
        for (const auto& a : expr.args) {
            if (a.name == name) return a.value.get();
        }
        std::size_t seen = 0;
        for (const auto& a : expr.args) {
            if (!a.name.empty()) continue;
            if (seen++ == index) return a.value.get();
        }
        return nullptr;
    };

    if (securityDepth_ > 0) {
        runtimeError("request.security cannot be nested", expr.loc);
    }

    const Expr* requestExpression = findExpr(2, "expression");
    if (!requestExpression) {
        runtimeError("request.security expects an expression argument", expr.loc);
    }

    Value timeframeValue = findValue(1, "timeframe");
    std::string timeframe = timeframeValue.isNa() ? options_.timeframe : timeframeValue.toString();
    TimeframeSpec spec = parseTimeframe(timeframe);
    if (!spec.valid) {
        runtimeError("unsupported timeframe '" + timeframe + "' in request.security", expr.loc);
    }

    Value gapsValue = findValue(3, "gaps");
    bool gapsOn = gapsValue.isString() && gapsValue.asString().find("gaps_on") != std::string::npos;
    Value lookaheadValue = findValue(4, "lookahead");
    bool lookaheadOn = lookaheadValue.isString() &&
                       lookaheadValue.asString().find("lookahead_on") != std::string::npos;

    std::vector<Bar> base;
    base.reserve(currentIndex_ + 1);
    for (std::size_t i = 0; i <= currentIndex_ && i < bars_.size(); ++i) base.push_back(bars_[i]);

    std::vector<std::int64_t> buckets;
    std::vector<Bar> aggregated = resampleBars(base, spec, buckets);
    std::vector<Value> values =
        evaluateExpressionOverBars(*requestExpression, aggregated, timeframe);

    std::int64_t baseBucket = timeframeBucket(currentBar().time, spec);
    int chosen = -1;
    for (std::size_t i = 0; i < buckets.size(); ++i) {
        if (lookaheadOn ? buckets[i] <= baseBucket : buckets[i] < baseBucket) {
            chosen = static_cast<int>(i);
        } else {
            break;
        }
    }
    if (chosen < 0 && !buckets.empty() && buckets.back() == baseBucket) {
        chosen = static_cast<int>(buckets.size()) - 1;
    }

    if (chosen < 0 || static_cast<std::size_t>(chosen) >= values.size()) {
        return Value::na();
    }
    if (gapsOn && securityDepth_ == 0) {
        // Only emit a value when the higher-timeframe series advances.
        CallState& state = callState(expr, "security_gap");
        if (state.b1 && state.i1 == chosen) return Value::na();
        state.b1 = true;
        state.i1 = chosen;
    }
    return values[static_cast<std::size_t>(chosen)];
}

// ---- scopes and variables ---------------------------------------------

void Engine::pushScope() { scopes_.push_back(Scope{}); }

void Engine::popScope() {
    if (!scopes_.empty()) scopes_.pop_back();
}

std::shared_ptr<Engine::Variable> Engine::findVariable(const std::string& name) const {
    for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it) {
        auto found = it->vars.find(name);
        if (found != it->vars.end()) return found->second;
    }
    auto it = globals_.find(name);
    return it == globals_.end() ? nullptr : it->second;
}

std::shared_ptr<Engine::Variable> Engine::createVariableInCurrentScope(const std::string& name) {
    if (scopes_.empty()) {
        auto& slot = globals_[name];
        if (!slot) {
            slot = std::make_shared<Variable>();
            globalOrder_.push_back(name);
        }
        return slot;
    }
    auto& slot = scopes_.back().vars[name];
    if (!slot) slot = std::make_shared<Variable>();
    return slot;
}

void Engine::assignVariable(const std::string& name, const Value& value, bool requireExisting,
                            SourceLoc loc) {
    if (requireExisting) {
        auto var = findVariable(name);
        if (!var) runtimeError("cannot assign to undefined variable '" + name + "'", loc);
        var->value = value;
        var->initialized = true;
        return;
    }

    if (scopes_.empty()) {
        auto var = createVariableInCurrentScope(name);
        var->value = value;
        var->initialized = true;
        return;
    }

    auto& current = scopes_.back().vars;
    auto it = current.find(name);
    if (it == current.end()) {
        auto var = std::make_shared<Variable>();
        var->value = value;
        var->initialized = true;
        current.emplace(name, std::move(var));
    } else {
        it->second->value = value;
        it->second->initialized = true;
    }
}

void Engine::recordNode(const Expr& expr, const Value& value) {
    if (!hasCurrentBar_) return;
    auto& history = nodeHistory_[&expr];
    ensureSize(history, currentIndex_);
    history[currentIndex_] = value;
}

void Engine::recordGlobalsAtBar() {
    if (!hasCurrentBar_) return;
    for (const auto& name : globalOrder_) {
        auto it = globals_.find(name);
        if (it == globals_.end() || !it->second) continue;
        ensureSize(it->second->history, currentIndex_);
        it->second->history[currentIndex_] = it->second->value;
    }
}

// ---- evaluation --------------------------------------------------------

Value Engine::eval(const Expr& expr) {
    Value value = evalImpl(expr);
    recordNode(expr, value);
    return value;
}

Value Engine::evalImpl(const Expr& expr) {
    switch (expr.kind) {
        case ExprKind::Number: return Value::number(expr.number);
        case ExprKind::String: return Value::string(expr.text);
        case ExprKind::Color: return Value::color(expr.text);
        case ExprKind::Boolean: return Value::boolean(expr.boolean);
        case ExprKind::Na: return Value::na();
        case ExprKind::Identifier: return resolveIdentifier(expr.text, expr.loc);
        case ExprKind::Array: {
            std::vector<Value> items;
            items.reserve(expr.children.size());
            for (const auto& child : expr.children) items.push_back(eval(*child));
            return Value::makeArray(std::move(items));
        }
        case ExprKind::Unary: {
            if (expr.children.empty()) return Value::na();
            Value v = eval(*expr.children[0]);
            if (expr.text == "-") return unaryNegate(v);
            if (expr.text == "+") return unaryPlus(v);
            return unaryNot(v);
        }
        case ExprKind::Binary: return evalBinary(expr);
        case ExprKind::Ternary: {
            if (expr.children.size() < 3) return Value::na();
            Value cond = eval(*expr.children[0]);
            return cond.truthy() ? eval(*expr.children[1]) : eval(*expr.children[2]);
        }
        case ExprKind::Call: return evalCall(expr);
        case ExprKind::Member: return evalMember(expr);
        case ExprKind::Index: return evalIndex(expr);
        case ExprKind::If: return evalIf(expr);
        case ExprKind::Switch: return evalSwitch(expr);
        case ExprKind::For: return evalFor(expr);
        case ExprKind::While: return evalWhile(expr);
    }
    return Value::na();
}

Value Engine::evalBinary(const Expr& expr) {
    if (expr.children.size() < 2) return Value::na();
    const std::string& op = expr.text;
    if (op == "and" || op == "&&") {
        Value left = eval(*expr.children[0]);
        if (!left.truthy()) return Value::boolean(false);
        Value right = eval(*expr.children[1]);
        return Value::boolean(right.truthy());
    }
    if (op == "or" || op == "||") {
        Value left = eval(*expr.children[0]);
        if (left.truthy()) return Value::boolean(true);
        Value right = eval(*expr.children[1]);
        return Value::boolean(right.truthy());
    }
    Value left = eval(*expr.children[0]);
    Value right = eval(*expr.children[1]);
    return applyBinaryOp(op, left, right);
}

Value Engine::evalIf(const Expr& expr) {
    if (!expr.condition) return Value::na();
    Value cond = eval(*expr.condition);
    if (cond.truthy()) return executeStatements(expr.thenBody);
    if (expr.hasElse) return executeStatements(expr.elseBody);
    return Value::na();
}

Value Engine::evalSwitch(const Expr& expr) {
    Value subject = expr.subject ? eval(*expr.subject) : Value::na();

    auto runCase = [&](const SwitchCaseAst& c) { return executeStatements(c.body); };

    for (const auto& c : expr.cases) {
        if (!c.test) continue;
        Value test = eval(*c.test);
        bool matched = expr.subject ? subject.equals(test) : test.truthy();
        if (matched) return runCase(c);
    }
    for (const auto& c : expr.cases) {
        if (c.test) continue;
        return runCase(c);
    }
    return Value::na();
}

Value Engine::evalFor(const Expr& expr) {
    return executeFor(expr.loopVar, expr.loopVars, expr.isForIn, expr.isTupleLoop, expr.from.get(),
                      expr.to.get(), expr.by.get(), expr.iterable.get(), expr.body);
}

Value Engine::evalWhile(const Expr& expr) {
    if (!expr.condition) return Value::na();
    return executeWhile(*expr.condition, expr.body);
}

Value Engine::resolveIdentifier(const std::string& name, SourceLoc loc) {
    if (name == "na") return Value::na();
    if (isBuiltinSeriesName(name)) return builtinBarValue(name, barIndex());
    if (name == "last_bar_index") {
        return Value::number(bars_.empty() ? 0.0 : static_cast<double>(bars_.size() - 1));
    }
    if (name == "timenow") {
        return Value::number(static_cast<double>(std::time(nullptr)));
    }

    if (auto var = findVariable(name)) return var->value;

    if (currentFunction_) {
        auto it = functionStates_.find(currentFunction_);
        if (it != functionStates_.end() && it->second.initialized.count(name)) {
            return it->second.values[name];
        }
    }

    if (isTimeComponent(name)) return timeComponentValue(currentBar().time, name);

    if (isNamespaceName(name) || program_->findFunction(name) || program_->findType(name) ||
        program_->findEnum(name)) {
        return Value::na();
    }

    if (options_.strictUndefined) {
        runtimeError("undefined identifier '" + name + "'", loc);
    }
    return Value::na();
}

Value Engine::evalMember(const Expr& expr) {
    if (expr.children.empty()) return Value::na();
    const Expr& object = *expr.children[0];

    if (object.kind == ExprKind::Identifier) {
        if (isDrawingNamespace(object.text) && expr.text == "all") {
            const auto& list = drawingObjects(object.text);
            std::vector<Value> items;
            items.reserve(list.size());
            for (const auto& objectPtr : list) {
                items.push_back(Value::object(objectPtr));
            }
            return Value::makeArray(std::move(items));
        }
        if (const EnumDecl* e = program_->findEnum(object.text)) {
            for (const auto& member : e->members) {
                if (member.name == expr.text) {
                    return Value::string(member.hasValue ? member.value : member.name);
                }
            }
            runtimeError("enum '" + object.text + "' has no member '" + expr.text + "'", expr.loc);
        }
        Value constant;
        if (object.text == "ta" && expr.text == "obv") {
            return invokeBuiltin(*this, "ta.obv", expr, {}, {});
        }
        if (lookupBuiltinConstant(object.text + "." + expr.text, *this, constant)) return constant;
    }

    Value base = eval(object);
    if (base.isObject()) {
        if (const Value* field = base.asObject()->find(expr.text)) return *field;
        runtimeError("object '" + base.asObject()->typeName + "' has no field '" + expr.text + "'",
                     expr.loc);
    }
    if (base.isArray() && expr.text == "size") {
        return Value::number(static_cast<double>(base.items().size()));
    }
    if (base.isArray() && expr.text == "tuple") {
        return Value::boolean(base.isTuple());
    }
    runtimeError("cannot access member '" + expr.text + "' on " +
                     std::string(base.typeName()),
                 expr.loc);
}

Value Engine::evalIndex(const Expr& expr) {
    if (expr.children.size() < 2) return Value::na();
    Value base = eval(*expr.children[0]);
    Value index = eval(*expr.children[1]);

    if (base.isArray()) {
        if (!index.isNumber()) return Value::na();
        double raw = index.asNumber();
        if (std::isnan(raw)) return Value::na();
        auto i = static_cast<long long>(raw);
        if (i < 0 || static_cast<std::size_t>(i) >= base.items().size()) return Value::na();
        return base.items()[static_cast<std::size_t>(i)];
    }

    if (!index.isNumber()) return Value::na();
    double raw = index.asNumber();
    if (std::isnan(raw)) return Value::na();
    int offset = static_cast<int>(raw);
    if (offset < 0) return Value::na();
    if (offset == 0) return base;
    return seriesAt(*expr.children[0], offset);
}

std::string Engine::calleePath(const Expr& expr) const { return calleePathOf(expr); }

Value Engine::evalArgs(const Expr& call, std::vector<Value>& positional,
                       std::unordered_map<std::string, Value>& named) {
    for (const auto& arg : call.args) {
        Value v = eval(*arg.value);
        if (arg.name.empty()) {
            positional.push_back(std::move(v));
        } else {
            named[arg.name] = std::move(v);
        }
    }
    return Value::na();
}

Value Engine::evalCall(const Expr& expr) {
    if (expr.children.empty()) return Value::na();
    const Expr& callee = *expr.children[0];
    std::string path = calleePath(callee);

    // Script declaration headers are accepted and ignored; the surrounding
    // harness provides symbol, timeframe and inputs.
    if (path == "indicator" || path == "strategy" || path == "library" || path == "study") {
        std::vector<Value> positional;
        std::unordered_map<std::string, Value> named;
        (void)evalArgs(expr, positional, named);
        return Value::na();
    }

    if (path == "request.security") {
        return evalRequestSecurity(expr);
    }

    if (!path.empty() && isBuiltinFunction(path)) {
        std::vector<Value> positional;
        std::unordered_map<std::string, Value> named;
        (void)evalArgs(expr, positional, named);
        return invokeBuiltin(*this, path, expr, positional, named);
    }

    if (callee.kind == ExprKind::Member && callee.text == "new" &&
        callee.children[0]->kind == ExprKind::Identifier) {
        if (const TypeDecl* type = program_->findType(callee.children[0]->text)) {
            std::vector<Value> positional;
            std::unordered_map<std::string, Value> named;
            (void)evalArgs(expr, positional, named);
            return constructObject(*type, std::move(positional), std::move(named), expr.loc);
        }
    }

    if (!path.empty()) {
        if (const FunctionDecl* fn = program_->findFunction(path)) {
            std::vector<Value> positional;
            std::unordered_map<std::string, Value> named;
            (void)evalArgs(expr, positional, named);
            return callFunction(*fn, std::move(positional), std::move(named), expr.loc);
        }
    }

    if (callee.kind == ExprKind::Identifier) {
        if (const FunctionDecl* fn = program_->findFunction(callee.text)) {
            std::vector<Value> positional;
            std::unordered_map<std::string, Value> named;
            (void)evalArgs(expr, positional, named);
            return callFunction(*fn, std::move(positional), std::move(named), expr.loc);
        }
    }

    if (callee.kind == ExprKind::Member && !callee.children.empty()) {
        Value receiver = eval(*callee.children[0]);
        std::vector<Value> positional;
        std::unordered_map<std::string, Value> named;
        (void)evalArgs(expr, positional, named);

        if (receiver.isObject()) {
            if (const FunctionDecl* method = program_->findFunction(callee.text)) {
                positional.insert(positional.begin(), receiver);
                return callFunction(*method, std::move(positional), std::move(named), expr.loc);
            }
            const std::string& typeName = receiver.asObject()->typeName;
            if (isDrawingNamespace(typeName)) {
                std::string base = typeName + "." + callee.text;
                if (isBuiltinFunction(base)) {
                    positional.insert(positional.begin(), receiver);
                    return invokeBuiltin(*this, base, expr, positional, named);
                }
            }
        }
        if (receiver.isArray()) {
            std::string base = "array." + callee.text;
            if (isBuiltinFunction(base)) {
                positional.insert(positional.begin(), receiver);
                return invokeBuiltin(*this, base, expr, positional, named);
            }
        }
        if (receiver.isString()) {
            std::string base = "str." + callee.text;
            if (isBuiltinFunction(base)) {
                positional.insert(positional.begin(), receiver);
                return invokeBuiltin(*this, base, expr, positional, named);
            }
        }
        runtimeError("method '" + callee.text + "' is not defined for " +
                         std::string(receiver.typeName()),
                     expr.loc);
    }

    runtimeError("'" + path + "' is not callable", expr.loc);
}

Value Engine::executeStatements(const std::vector<StmtPtr>& statements) {
    Value last = Value::na();
    for (const auto& stmt : statements) last = executeStmt(*stmt);
    return last;
}

Value Engine::executeStmt(const Stmt& stmt) {
    switch (stmt.kind) {
        case StmtKind::Import:
        case StmtKind::EnumDecl:
        case StmtKind::TypeDecl:
        case StmtKind::FunctionDecl:
            return Value::na();
        case StmtKind::ExprStmt:
            return stmt.expr ? eval(*stmt.expr) : Value::na();
        case StmtKind::VarDecl:
            return executeVarDecl(stmt);
        case StmtKind::Assign:
            return executeAssignment(stmt);
        case StmtKind::If: {
            if (!stmt.condition) return Value::na();
            Value cond = eval(*stmt.condition);
            if (cond.truthy()) return executeStatements(stmt.thenBody);
            if (stmt.hasElse) return executeStatements(stmt.elseBody);
            return Value::na();
        }
        case StmtKind::For:
            return executeFor(stmt.loopVar, stmt.loopVars, stmt.isForIn, stmt.isTupleLoop,
                              stmt.from.get(), stmt.to.get(), stmt.by.get(), stmt.iterable.get(),
                              stmt.body);
        case StmtKind::While:
            if (!stmt.condition) return Value::na();
            return executeWhile(*stmt.condition, stmt.body);
        case StmtKind::Break:
            throw BreakSignal{};
        case StmtKind::Continue:
            throw ContinueSignal{};
        case StmtKind::Once:
            return executeOnce(stmt);
        case StmtKind::TupleAssign: {
            Value value = stmt.value ? eval(*stmt.value) : Value::na();
            std::vector<Value> items;
            if (value.isArray()) {
                items = value.items();
            } else if (!value.isNa()) {
                items.push_back(value);
            }
            Value last = Value::na();
            for (std::size_t i = 0; i < stmt.tupleNames.size(); ++i) {
                Value v = i < items.size() ? items[i] : Value::na();
                assignVariable(stmt.tupleNames[i], v, false, stmt.loc);
                last = v;
            }
            return last;
        }
        case StmtKind::Block:
            return executeStatements(stmt.body);
    }
    return Value::na();
}

Value Engine::executeVarDecl(const Stmt& stmt) {
    Value last = Value::na();
    for (const auto& item : stmt.vars) {
        const bool persistent = item.isVar || item.isVarip;

        if (persistent && currentFunction_) {
            auto& state = functionStates_[currentFunction_];
            Value value;
            if (state.initialized.count(item.name)) {
                value = state.values[item.name];
            } else {
                value = item.init ? eval(*item.init) : Value::na();
                state.values[item.name] = value;
                state.initialized.insert(item.name);
            }
            assignVariable(item.name, value, false, item.loc);
            last = value;
            continue;
        }

        auto var = createVariableInCurrentScope(item.name);
        var->isVar = persistent;

        if (persistent && var->initialized) {
            last = var->value;
            continue;
        }

        Value value = item.init ? eval(*item.init) : Value::na();
        var->value = value;
        var->initialized = true;
        last = value;
    }
    return last;
}

Value Engine::executeAssignment(const Stmt& stmt) {
    if (!stmt.target) return Value::na();
    Value rhs = stmt.value ? eval(*stmt.value) : Value::na();
    const std::string& op = stmt.assignOp;

    auto currentValue = [&](const Expr& target) -> Value {
        if (target.kind == ExprKind::Identifier) {
            auto var = findVariable(target.text);
            return var ? var->value : Value::na();
        }
        if (target.kind == ExprKind::Member) {
            Value object = eval(*target.children[0]);
            if (object.isObject()) {
                if (const Value* field = object.asObject()->find(target.text)) return *field;
            }
            return Value::na();
        }
        if (target.kind == ExprKind::Index) {
            Value base = eval(*target.children[0]);
            Value index = eval(*target.children[1]);
            if (base.isArray() && index.isNumber()) {
                auto i = static_cast<long long>(index.asNumber());
                if (i >= 0 && static_cast<std::size_t>(i) < base.items().size()) {
                    return base.items()[static_cast<std::size_t>(i)];
                }
            }
            return Value::na();
        }
        return Value::na();
    };

    auto assignTarget = [&](const Expr& target, const Value& value, bool requireExisting) {
        if (target.kind == ExprKind::Identifier) {
            assignVariable(target.text, value, requireExisting, target.loc);
            return;
        }
        if (target.kind == ExprKind::Member) {
            Value object = eval(*target.children[0]);
            if (!object.isObject()) {
                runtimeError("cannot assign member on non-object value", target.loc);
            }
            object.asObject()->set(target.text, value);
            return;
        }
        if (target.kind == ExprKind::Index) {
            Value base = eval(*target.children[0]);
            Value index = eval(*target.children[1]);
            if (!base.isArray() || !index.isNumber()) {
                runtimeError("cannot assign through index on non-array value", target.loc);
            }
            auto i = static_cast<long long>(index.asNumber());
            if (i < 0 || static_cast<std::size_t>(i) >= base.items().size()) {
                runtimeError("array index out of range", target.loc);
            }
            base.items()[static_cast<std::size_t>(i)] = value;
            return;
        }
        runtimeError("invalid assignment target", target.loc);
    };

    if (op == "=") {
        assignTarget(*stmt.target, rhs, false);
        return rhs;
    }
    if (op == ":=") {
        assignTarget(*stmt.target, rhs, true);
        return rhs;
    }

    Value current = currentValue(*stmt.target);
    Value result = applyBinaryOp(op.substr(0, op.size() - 1), current, rhs);
    assignTarget(*stmt.target, result, true);
    return result;
}

Value Engine::executeFor(const std::string& loopVar, const std::vector<std::string>& loopVars,
                         bool isForIn, bool isTupleLoop, const Expr* from, const Expr* to,
                         const Expr* by, const Expr* iterable, const std::vector<StmtPtr>& body) {
    Value last = Value::na();
    std::size_t iterations = 0;

    auto guard = [&]() {
        if (++iterations > options_.maxLoopIterations) {
            runtimeError("loop iteration limit exceeded");
        }
    };

    if (isForIn) {
        if (!iterable) return Value::na();
        Value collection = eval(*iterable);
        if (!collection.isArray()) {
            runtimeError("for-in loop requires an array", iterable->loc);
        }
        const auto items = collection.items();
        for (const auto& item : items) {
            guard();
            pushScope();
            if (isTupleLoop) {
                for (std::size_t i = 0; i < loopVars.size(); ++i) {
                    Value v = Value::na();
                    if (item.isArray() && i < item.items().size()) v = item.items()[i];
                    else if (i == 0) v = item;
                    assignVariable(loopVars[i], v, false, iterable->loc);
                }
            } else {
                assignVariable(loopVar, item, false, iterable->loc);
            }

            bool broke = false;
            try {
                last = executeStatements(body);
            } catch (const ContinueSignal&) {
            } catch (const BreakSignal&) {
                broke = true;
            }
            popScope();
            if (broke) break;
        }
        return last;
    }

    if (!from || !to) return Value::na();
    Value startValue = eval(*from);
    Value endValue = eval(*to);
    Value stepValue = by ? eval(*by) : Value::number(1.0);
    if (!startValue.isNumber() || !endValue.isNumber() || !stepValue.isNumber()) {
        runtimeError("for loop bounds must be numbers", from->loc);
    }
    const double start = startValue.asNumber();
    const double end = endValue.asNumber();
    const double step = stepValue.asNumber();
    if (step == 0.0 || std::isnan(step)) {
        runtimeError("for loop step must be non-zero", by ? by->loc : from->loc);
    }

    for (double i = start; step > 0 ? i <= end : i >= end; i += step) {
        guard();
        pushScope();
        assignVariable(loopVar, Value::number(i), false, from->loc);
        bool broke = false;
        try {
            last = executeStatements(body);
        } catch (const ContinueSignal&) {
        } catch (const BreakSignal&) {
            broke = true;
        }
        popScope();
        if (broke) break;
    }
    return last;
}

Value Engine::executeWhile(const Expr& condition, const std::vector<StmtPtr>& body) {
    Value last = Value::na();
    std::size_t iterations = 0;
    while (true) {
        Value cond = eval(condition);
        if (!cond.truthy()) break;
        if (++iterations > options_.maxLoopIterations) {
            runtimeError("while loop iteration limit exceeded", condition.loc);
        }
        pushScope();
        bool broke = false;
        try {
            last = executeStatements(body);
        } catch (const ContinueSignal&) {
        } catch (const BreakSignal&) {
            broke = true;
        }
        popScope();
        if (broke) break;
    }
    return last;
}

Value Engine::executeOnce(const Stmt& stmt) {
    if (onceDone_.count(&stmt)) return Value::na();
    if (stmt.condition) {
        Value cond = eval(*stmt.condition);
        if (!cond.truthy()) return Value::na();
    }
    Value value = executeStatements(stmt.onceBody);
    onceDone_.insert(&stmt);
    return value;
}

Value Engine::callFunction(const FunctionDecl& fn, std::vector<Value> positional,
                           std::unordered_map<std::string, Value> named, SourceLoc loc) {
    if (callDepth_ >= options_.maxCallDepth) {
        runtimeError("maximum function call depth exceeded in '" + fn.name + "'", loc);
    }

    struct DepthGuard {
        int& depth;
        explicit DepthGuard(int& d) : depth(d) { ++depth; }
        ~DepthGuard() { --depth; }
    } depthGuard(callDepth_);

    pushScope();
    const FunctionDecl* previousFunction = currentFunction_;
    currentFunction_ = &fn;

    auto cleanup = [&](bool pop) {
        currentFunction_ = previousFunction;
        if (pop) popScope();
    };

    if (positional.size() > fn.params.size()) {
        cleanup(true);
        runtimeError("too many arguments in call to '" + fn.name + "'", loc);
    }

    for (std::size_t i = 0; i < fn.params.size(); ++i) {
        const Param& param = fn.params[i];
        Value value;
        bool bound = false;
        auto namedIt = named.find(param.name);
        if (namedIt != named.end()) {
            value = namedIt->second;
            named.erase(namedIt);
            bound = true;
        } else if (i < positional.size()) {
            value = positional[i];
            bound = true;
        } else if (param.defaultValue) {
            value = eval(*param.defaultValue);
            bound = true;
        }
        if (!bound) value = Value::na();

        auto var = std::make_shared<Variable>();
        var->value = value;
        var->initialized = true;
        scopes_.back().vars[param.name] = std::move(var);
    }

    if (!named.empty()) {
        std::string first = named.begin()->first;
        cleanup(true);
        runtimeError("unknown named argument '" + first + "' in call to '" + fn.name + "'", loc);
    }

    Value result = Value::na();
    try {
        result = executeStatements(fn.body);
    } catch (const BreakSignal&) {
        cleanup(true);
        runtimeError("'break' cannot escape a function", loc);
    } catch (const ContinueSignal&) {
        cleanup(true);
        runtimeError("'continue' cannot escape a function", loc);
    } catch (...) {
        cleanup(true);
        throw;
    }

    auto stateIt = functionStates_.find(&fn);
    if (stateIt != functionStates_.end()) {
        for (auto& [name, value] : stateIt->second.values) {
            auto localIt = scopes_.back().vars.find(name);
            if (localIt != scopes_.back().vars.end()) value = localIt->second->value;
        }
    }

    cleanup(true);
    return result;
}

Value Engine::constructObject(const TypeDecl& type, std::vector<Value> positional,
                              std::unordered_map<std::string, Value> named, SourceLoc loc) {
    auto object = std::make_shared<ObjectValue>();
    object->typeName = type.name;

    std::size_t argIndex = 0;
    for (const auto& field : type.fields) {
        Value value;
        auto namedIt = named.find(field.name);
        if (namedIt != named.end()) {
            value = namedIt->second;
            named.erase(namedIt);
        } else if (argIndex < positional.size()) {
            value = positional[argIndex++];
        } else if (field.defaultValue) {
            value = eval(*field.defaultValue);
        } else {
            value = Value::na();
        }
        object->fields.emplace_back(field.name, std::move(value));
    }

    if (!named.empty()) {
        runtimeError("unknown field '" + named.begin()->first + "' for type '" + type.name + "'",
                     loc);
    }
    if (argIndex < positional.size()) {
        runtimeError("too many constructor arguments for type '" + type.name + "'", loc);
    }

    return Value::object(std::move(object));
}

std::string calleePathOf(const Expr& expr) {
    if (expr.kind == ExprKind::Identifier) return expr.text;
    if (expr.kind == ExprKind::Member && !expr.children.empty()) {
        std::string base = calleePathOf(*expr.children[0]);
        if (base.empty()) return {};
        return base + "." + expr.text;
    }
    return {};
}

}  // namespace pine
