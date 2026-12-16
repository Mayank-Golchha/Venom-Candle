#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <deque>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "pine/ast.hpp"
#include "pine/diagnostics.hpp"
#include "pine/value.hpp"
#include "pine/time.hpp"

namespace pine {

struct Bar {
    double open = 0.0;
    double high = 0.0;
    double low = 0.0;
    double close = 0.0;
    double volume = 0.0;
    std::int64_t time = 0;
    // Venom Candle order-flow extensions. These are populated from classified
    // trades/footprints; they are zero when the data source has no side data.
    double buy_volume = 0.0;
    double sell_volume = 0.0;
    double delta = 0.0;
    double delta_percent = 0.0; // delta / (buy_volume + sell_volume) * 100

    void setOrderFlow(double buy, double sell) noexcept {
        buy_volume = buy;
        sell_volume = sell;
        delta = buy - sell;
        const double total = buy + sell;
        delta_percent = total > 0.0 ? delta / total * 100.0 : 0.0;
    }
};

struct PlotRecord {
    std::size_t barIndex = 0;
    std::string kind = "plot";
    std::string title;
    Value value;
    Value color;
    int linewidth = 1;
    std::string style;
    std::size_t plotIndex = 0;
};

struct AlertRecord {
    std::size_t barIndex = 0;
    std::string message;
    std::string frequency;
};

struct CallState {
    bool b1 = false;
    bool b2 = false;
    bool b3 = false;
    int i1 = 0;
    int i2 = 0;
    double d1 = 0.0;
    double d2 = 0.0;
    double d3 = 0.0;
    double d4 = 0.0;
    double d5 = 0.0;
    double d6 = 0.0;
    Value v1;
    Value v2;
    Value v3;
    std::deque<Value> window;
    std::deque<double> numbers;
    std::deque<double> numbers2;
    std::vector<Value> history;
    std::vector<Value> history2;

    // Reusable exponential/rolling mean slot used by the extended ta.* set.
    struct SmoothSlot {
        bool ready = false;
        double value = 0.0;
        double sum = 0.0;
        int count = 0;

        double update(double x, int length, double alpha) {
            if (std::isnan(x) || length <= 0) return std::numeric_limits<double>::quiet_NaN();
            if (!ready) {
                sum += x;
                ++count;
                if (count < length) return std::numeric_limits<double>::quiet_NaN();
                value = sum / static_cast<double>(length);
                ready = true;
                return value;
            }
            value = alpha * x + (1.0 - alpha) * value;
            return value;
        }

        double ema(double x, int length) {
            return update(x, length, 2.0 / (static_cast<double>(length) + 1.0));
        }

        double rma(double x, int length) {
            return update(x, length, 1.0 / static_cast<double>(length));
        }
    };

    std::array<SmoothSlot, 8> smooth;
    std::array<double, 8> vars{};
    std::array<int, 8> ivars{};
    std::array<std::int64_t, 4> tvars{};
};

struct EngineOptions {
    std::size_t maxLoopIterations = 1'000'000;
    int maxCallDepth = 256;
    bool strictUndefined = true;
    std::string timeframe = "1";
    std::string symbol = "TEST";
    std::unordered_map<std::string, Value> inputs;
};

class Engine {
public:
    explicit Engine(std::shared_ptr<Program> program, EngineOptions options = {});
    ~Engine();

    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    void reset();
    void run(const std::vector<Bar>& bars);
    void runBar(const Bar& bar);

    [[nodiscard]] const std::vector<Bar>& bars() const { return bars_; }
    [[nodiscard]] const Bar& currentBar() const;
    [[nodiscard]] int barIndex() const { return static_cast<int>(currentIndex_); }
    [[nodiscard]] bool isLastBar() const;
    [[nodiscard]] bool stopped() const { return stopped_; }
    [[nodiscard]] bool hasErrors() const { return diagnostics_.hasErrors(); }
    [[nodiscard]] const DiagnosticBag& diagnostics() const { return diagnostics_; }
    [[nodiscard]] const std::vector<PlotRecord>& plots() const { return plots_; }
    [[nodiscard]] const std::vector<AlertRecord>& alerts() const { return alerts_; }
    [[nodiscard]] const EngineOptions& options() const { return options_; }
    [[nodiscard]] const Program& program() const { return *program_; }

    [[nodiscard]] bool hasGlobal(const std::string& name) const;
    [[nodiscard]] Value getGlobal(const std::string& name) const;
    [[nodiscard]] Value getGlobalAt(const std::string& name, int barIndex) const;
    [[nodiscard]] const std::vector<std::string>& globalNames() const { return globalOrder_; }

    using ObjectPtr = std::shared_ptr<ObjectValue>;
    [[nodiscard]] const std::vector<ObjectPtr>& labels() const;
    [[nodiscard]] const std::vector<ObjectPtr>& lines() const;
    [[nodiscard]] const std::vector<ObjectPtr>& boxes() const;
    [[nodiscard]] const std::vector<ObjectPtr>& tables() const;
    [[nodiscard]] const std::vector<ObjectPtr>& linefills() const;
    [[nodiscard]] const std::vector<ObjectPtr>& drawingObjects(std::string_view kind) const;
    void addDrawingObject(const std::string& kind, ObjectPtr object);
    bool removeDrawingObject(const std::string& kind, const ObjectPtr& object);

    // Evaluates one expression across a separate bar series, used by
    // request.security to evaluate in the requested timeframe context.
    [[nodiscard]] std::vector<Value> evaluateExpressionOverBars(
        const Expr& expr, const std::vector<Bar>& bars, const std::string& timeframe = {});

    CallState& callState(const Expr& call, std::string key = {});
    void recordPlot(PlotRecord record, const Expr& call);
    void recordAlert(AlertRecord record);
    void error(std::string message, SourceLoc loc = {});
    [[noreturn]] void runtimeError(std::string message, SourceLoc loc = {});

    // Used by the builtin library.
    [[nodiscard]] Value builtinBarValue(std::string_view name, int barIndex) const;
    [[nodiscard]] bool isBuiltinSeriesName(std::string_view name) const;
    [[nodiscard]] Value seriesAt(const Expr& base, int offset);
    [[nodiscard]] Value lookupInput(const std::string& key, const Value& fallback) const;

private:
    struct Variable {
        Value value;
        bool initialized = false;
        bool isVar = false;
        std::vector<Value> history;
    };

    struct Scope {
        std::unordered_map<std::string, std::shared_ptr<Variable>> vars;
    };

    struct FunctionState {
        std::unordered_map<std::string, Value> values;
        std::unordered_set<std::string> initialized;
    };

    Value eval(const Expr& expr);
    Value evalImpl(const Expr& expr);
    Value evalCall(const Expr& expr);
    Value evalMember(const Expr& expr);
    Value evalIndex(const Expr& expr);
    Value evalBinary(const Expr& expr);
    Value evalIf(const Expr& expr);
    Value evalSwitch(const Expr& expr);
    Value evalFor(const Expr& expr);
    Value evalWhile(const Expr& expr);
    Value evalRequestSecurity(const Expr& expr);

    Value executeStatements(const std::vector<StmtPtr>& statements);
    Value executeStmt(const Stmt& stmt);
    Value executeFor(const std::string& loopVar, const std::vector<std::string>& loopVars,
                     bool isForIn, bool isTupleLoop, const Expr* from, const Expr* to,
                     const Expr* by, const Expr* iterable, const std::vector<StmtPtr>& body);
    Value executeWhile(const Expr& condition, const std::vector<StmtPtr>& body);
    Value executeOnce(const Stmt& stmt);
    Value executeVarDecl(const Stmt& stmt);
    Value executeAssignment(const Stmt& stmt);

    Value callFunction(const FunctionDecl& fn, std::vector<Value> positional,
                       std::unordered_map<std::string, Value> named, SourceLoc loc);
    Value constructObject(const TypeDecl& type, std::vector<Value> positional,
                          std::unordered_map<std::string, Value> named, SourceLoc loc);

    Value evalArgs(const Expr& call, std::vector<Value>& positional,
                   std::unordered_map<std::string, Value>& named);
    [[nodiscard]] std::string calleePath(const Expr& expr) const;

    Value resolveIdentifier(const std::string& name, SourceLoc loc);
    std::shared_ptr<Variable> findVariable(const std::string& name) const;
    std::shared_ptr<Variable> findOrCreateVariable(const std::string& name);
    std::shared_ptr<Variable> createVariableInCurrentScope(const std::string& name);
    void assignVariable(const std::string& name, const Value& value, bool requireExisting,
                        SourceLoc loc);

    void executeCurrentBar();
    void pushScope();
    void popScope();
    void recordNode(const Expr& expr, const Value& value);
    void recordGlobalsAtBar();

    std::shared_ptr<Program> program_;
    EngineOptions options_;
    DiagnosticBag diagnostics_;

    std::vector<Bar> bars_;
    std::size_t currentIndex_ = 0;
    bool hasCurrentBar_ = false;
    bool stopped_ = false;

    std::unordered_map<std::string, std::shared_ptr<Variable>> globals_;
    std::vector<std::string> globalOrder_;
    std::vector<Scope> scopes_;

    std::unordered_map<const Expr*, std::vector<Value>> nodeHistory_;
    std::unordered_map<const Expr*, std::unordered_map<std::string, std::shared_ptr<CallState>>>
        callStates_;
    std::unordered_map<const FunctionDecl*, FunctionState> functionStates_;
    std::unordered_set<const Stmt*> onceDone_;
    std::unordered_map<std::string, std::vector<ObjectPtr>> drawings_;
    int securityDepth_ = 0;
    const Expr* expressionRoot_ = nullptr;
    std::vector<Value> expressionResults_;

    std::vector<PlotRecord> plots_;
    std::unordered_map<const Expr*, std::size_t> plotIndices_;
    std::vector<AlertRecord> alerts_;
    std::size_t plotCounter_ = 0;
    int callDepth_ = 0;
    const FunctionDecl* currentFunction_ = nullptr;
};

[[nodiscard]] std::string calleePathOf(const Expr& expr);

}  // namespace pine
