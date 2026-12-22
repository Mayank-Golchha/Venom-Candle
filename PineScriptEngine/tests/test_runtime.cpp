#include "test_framework.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "pine/compiler.hpp"
#include "pine/engine.hpp"

using namespace pine;

namespace {

std::vector<Bar> makeBars(const std::vector<double>& closes) {
    std::vector<Bar> bars;
    bars.reserve(closes.size());
    double previous = closes.empty() ? 0.0 : closes.front();
    for (std::size_t i = 0; i < closes.size(); ++i) {
        Bar bar;
        bar.open = previous;
        bar.close = closes[i];
        bar.high = std::max(bar.open, bar.close) + 0.5;
        bar.low = std::min(bar.open, bar.close) - 0.5;
        bar.volume = 100.0 + static_cast<double>(i);
        bar.time = 1577836800 + static_cast<std::int64_t>(i) * 3600;
        bars.push_back(bar);
        previous = closes[i];
    }
    return bars;
}

struct Fixture {
    CompileResult compiled;
    std::unique_ptr<Engine> engine;
};

Fixture runScript(const std::string& source, const std::vector<double>& closes = {1.0, 2.0, 3.0},
                  EngineOptions options = {}) {
    Fixture fixture;
    fixture.compiled = compile(source, "test.pine");
    if (fixture.compiled.ok()) {
        fixture.engine = std::make_unique<Engine>(fixture.compiled.program, std::move(options));
        fixture.engine->run(makeBars(closes));
    }
    return fixture;
}

double num(const Engine& engine, const std::string& name) {
    return engine.getGlobal(name).asNumber();
}

bool na(const Engine& engine, const std::string& name) { return engine.getGlobal(name).isNa(); }

}  // namespace

PINE_TEST(Runtime, ArithmeticAndPrecedence) {
    auto f = runScript(
        "x = 1 + 2 * 3\n"
        "y = (1 + 2) * 3\n"
        "z = 7 / 2\n"
        "w = 7 % 4\n"
        "neg = -(2 + 3)\n"
        "pow = 2 + 3 * 4 - 6 / 2\n");
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_NEAR(num(*f.engine, "x"), 7.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "y"), 9.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "z"), 3.5, 1e-9);
    CHECK_NEAR(num(*f.engine, "w"), 3.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "neg"), -5.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "pow"), 11.0, 1e-9);
}

PINE_TEST(Runtime, ComparisonAndLogic) {
    auto f = runScript(
        "a = 1 < 2\n"
        "b = 1 == 1 and 2 > 1\n"
        "c = false or true\n"
        "d = not false\n"
        "e = na == na\n"
        "g = 3 >= 3\n"
        "h = 3 != 4\n");
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK(f.engine->getGlobal("a").asBool());
    CHECK(f.engine->getGlobal("b").asBool());
    CHECK(f.engine->getGlobal("c").asBool());
    CHECK(f.engine->getGlobal("d").asBool());
    CHECK_FALSE(f.engine->getGlobal("e").asBool());
    CHECK(f.engine->getGlobal("g").asBool());
    CHECK(f.engine->getGlobal("h").asBool());
}

PINE_TEST(Runtime, VarPersistsAcrossBars) {
    auto f = runScript("var count = 0\ncount += 1\n", {1, 1, 1, 1, 1});
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_NEAR(num(*f.engine, "count"), 5.0, 1e-9);
    CHECK_NEAR(f.engine->getGlobalAt("count", 0).asNumber(), 1.0, 1e-9);
    CHECK_NEAR(f.engine->getGlobalAt("count", 2).asNumber(), 3.0, 1e-9);
}

PINE_TEST(Runtime, VaripPersists) {
    auto f = runScript("varip total = 10\ntotal += bar_index\n", {1, 1, 1, 1});
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    // bar indices 0 + 1 + 2 + 3 added to the initial value
    CHECK_NEAR(num(*f.engine, "total"), 16.0, 1e-9);
}

PINE_TEST(Runtime, PlainDeclarationsResetEachBar) {
    auto f = runScript("x = 0\nx = x + 1\n", {1, 2, 3, 4});
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_NEAR(num(*f.engine, "x"), 1.0, 1e-9);
}

PINE_TEST(Runtime, BuiltinSeriesLookback) {
    auto f = runScript("prev = close[1]\nprev2 = close[2]\n", {1, 2, 3, 4, 5});
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_NEAR(num(*f.engine, "prev"), 4.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "prev2"), 3.0, 1e-9);
    CHECK(na(*f.engine, "close"));
}

PINE_TEST(Runtime, GlobalSeriesLookback) {
    auto f = runScript("y = close * 2\nz = y[1]\n", {1, 2, 3, 4, 5});
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_NEAR(num(*f.engine, "y"), 10.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "z"), 8.0, 1e-9);
    CHECK_NEAR(f.engine->getGlobalAt("z", 4).asNumber(), 8.0, 1e-9);
}

PINE_TEST(Runtime, ExpressionSeriesLookback) {
    auto f = runScript("z = (close * 2)[1]\n", {1, 2, 3, 4, 5});
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_NEAR(num(*f.engine, "z"), 8.0, 1e-9);
}

PINE_TEST(Runtime, IfElseAndTernary) {
    auto f = runScript(
        "dir = close > open ? 1 : -1\n"
        "var tag = 0\n"
        "if close > 2\n"
        "    tag = 1\n"
        "else\n"
        "    tag = 0\n",
        {1, 2, 3, 4});
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_NEAR(num(*f.engine, "dir"), 1.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "tag"), 1.0, 1e-9);
}

PINE_TEST(Runtime, ForLoops) {
    auto f = runScript(
        "s = 0\n"
        "for i = 1 to 4\n"
        "    s += i\n"
        "t = 0\n"
        "for j = 0 to 8 by 2\n"
        "    t += j\n"
        "u = 0\n"
        "for k = 3 to 1\n"
        "    u += 1\n");
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_NEAR(num(*f.engine, "s"), 10.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "t"), 20.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "u"), 0.0, 1e-9);
}

PINE_TEST(Runtime, ForInAndTupleLoop) {
    auto f = runScript(
        "arr = array.from(10, 20, 30)\n"
        "s = 0\n"
        "for v in arr\n"
        "    s += v\n"
        "pairs = array.from(array.from(1, 2), array.from(3, 4))\n"
        "t = 0\n"
        "for [a, b] in pairs\n"
        "    t += a * b\n");
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_NEAR(num(*f.engine, "s"), 60.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "t"), 14.0, 1e-9);
}

PINE_TEST(Runtime, BreakAndContinue) {
    auto f = runScript(
        "s = 0\n"
        "for i = 0 to 10\n"
        "    if i == 3\n"
        "        break\n"
        "    s += i\n"
        "t = 0\n"
        "for i = 0 to 5\n"
        "    if i % 2 == 0\n"
        "        continue\n"
        "    t += i\n");
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_NEAR(num(*f.engine, "s"), 3.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "t"), 9.0, 1e-9);
}

PINE_TEST(Runtime, WhileLoop) {
    auto f = runScript(
        "var i = 0\n"
        "s = 0\n"
        "while i < 5\n"
        "    s += i\n"
        "    i += 1\n");
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_NEAR(num(*f.engine, "i"), 5.0, 1e-9);
    CHECK_NEAR(f.engine->getGlobalAt("s", 0).asNumber(), 10.0, 1e-9);
}

PINE_TEST(Runtime, SwitchExpression) {
    auto f = runScript(
        "sig = \"sell\"\n"
        "x = switch sig\n"
        "    \"buy\" => 1\n"
        "    \"sell\" => -1\n"
        "    => 0\n"
        "y = switch\n"
        "    close > 2 => 10\n"
        "    => 20\n");
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_NEAR(num(*f.engine, "x"), -1.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "y"), 10.0, 1e-9);
}

PINE_TEST(Runtime, FunctionDeclarationAndCall) {
    auto f = runScript("add(a, b) => a + b\nx = add(2, 3)\n");
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_NEAR(num(*f.engine, "x"), 5.0, 1e-9);
}

PINE_TEST(Runtime, FunctionDefaultAndNamedArguments) {
    auto f = runScript(
        "scale(x, k = 2) => x * k\n"
        "a = scale(3)\n"
        "b = scale(3, k = 10)\n"
        "c = scale(x = 4, k = 5)\n");
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_NEAR(num(*f.engine, "a"), 6.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "b"), 30.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "c"), 20.0, 1e-9);
}

PINE_TEST(Runtime, RecursiveFunction) {
    auto f = runScript(
        "fact(n) =>\n"
        "    if n <= 1\n"
        "        1\n"
        "    else\n"
        "        n * fact(n - 1)\n"
        "x = fact(5)\n");
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_NEAR(num(*f.engine, "x"), 120.0, 1e-9);
}

PINE_TEST(Runtime, FunctionLocalVar) {
    auto f = runScript(
        "counter() =>\n"
        "    var n = 0\n"
        "    n += 1\n"
        "    n\n"
        "a = counter()\n"
        "b = counter()\n",
        {1});
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_NEAR(num(*f.engine, "a"), 1.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "b"), 2.0, 1e-9);
}

PINE_TEST(Runtime, ObjectConstructionAndMethod) {
    auto f = runScript(
        "type Point\n"
        "    float x = 0.0\n"
        "    float y = 0.0\n"
        "method float length(Point p) =>\n"
        "    math.sqrt(p.x * p.x + p.y * p.y)\n"
        "p = Point.new(x = 3.0, y = 4.0)\n"
        "d = p.length()\n");
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_NEAR(num(*f.engine, "d"), 5.0, 1e-9);
}

PINE_TEST(Runtime, ObjectFieldAssignment) {
    auto f = runScript(
        "type Point\n"
        "    float x = 0.0\n"
        "    float y = 0.0\n"
        "p = Point.new(1.0, 2.0)\n"
        "p.x = 10.0\n"
        "q = p.x\n");
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_NEAR(num(*f.engine, "q"), 10.0, 1e-9);
}

PINE_TEST(Runtime, TupleDestructuring) {
    auto f = runScript(
        "[a, b] = [1, 2]\n"
        "[c, d] = array.from(5, 6)\n");
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_NEAR(num(*f.engine, "a"), 1.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "b"), 2.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "c"), 5.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "d"), 6.0, 1e-9);
}

PINE_TEST(Runtime, ArrayElementAssignment) {
    auto f = runScript(
        "var a = array.new<int>(3, 0)\n"
        "a[1] = close\n"
        "x = a[1]\n"
        "n = a.size\n");
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_NEAR(num(*f.engine, "x"), 3.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "n"), 3.0, 1e-9);
}

PINE_TEST(Runtime, OnceRunsOnce) {
    auto f = runScript(
        "var hits = 0\n"
        "once\n"
        "    hits += 1\n",
        {1, 1, 1, 1});
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_NEAR(num(*f.engine, "hits"), 1.0, 1e-9);
}

PINE_TEST(Runtime, OnceWithCondition) {
    auto f = runScript(
        "var hits = 0\n"
        "once close > 2\n"
        "    hits += 1\n",
        {1, 2, 3, 4});
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_NEAR(num(*f.engine, "hits"), 1.0, 1e-9);
}

PINE_TEST(Runtime, BreakOutsideLoopReportsError) {
    auto f = runScript("x = 1\nbreak\n");
    CHECK(f.compiled.ok());
    CHECK(f.engine != nullptr);
    CHECK(f.engine->hasErrors());
    CHECK(f.engine->stopped());
}

PINE_TEST(Runtime, UndefinedIdentifierReportsError) {
    auto f = runScript("x = missing + 1\n");
    CHECK(f.compiled.ok());
    CHECK(f.engine != nullptr);
    CHECK(f.engine->hasErrors());
    CHECK(f.engine->diagnostics().all().front().message.find("missing") != std::string::npos);
}

PINE_TEST(Runtime, NaPropagationAndDivisionByZero) {
    auto f = runScript(
        "a = na + 1\n"
        "b = 1 / 0\n"
        "c = na > 1\n"
        "d = na == 1\n");
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK(na(*f.engine, "a"));
    CHECK(na(*f.engine, "b"));
    CHECK(na(*f.engine, "c"));
    CHECK_FALSE(f.engine->getGlobal("d").asBool());
}

PINE_TEST(Runtime, StringConcatenation) {
    auto f = runScript(
        "s = \"close=\" + str.tostring(close)\n"
        "t = \"a\" + \"b\" + \"c\"\n");
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_EQ(f.engine->getGlobal("s").asString(), std::string("close=3"));
    CHECK_EQ(f.engine->getGlobal("t").asString(), std::string("abc"));
}

PINE_TEST(Runtime, PlotRecording) {
    auto f = runScript("plot(close, title=\"Price\", color=color.red)\n", {1, 2, 3});
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_EQ(f.engine->plots().size(), 3u);
    const PlotRecord& last = f.engine->plots().back();
    CHECK_EQ(last.kind, std::string("plot"));
    CHECK_EQ(last.title, std::string("Price"));
    CHECK_EQ(last.color.asString(), std::string("#FF0000"));
    CHECK_NEAR(last.value.asNumber(), 3.0, 1e-9);
    CHECK_EQ(f.engine->plots().front().value.asNumber(), 1.0);
}

PINE_TEST(Runtime, BarstateIsLast) {
    auto f = runScript(
        "is_last = barstate.islast\n"
        "is_first = barstate.isfirst\n",
        {1, 2, 3, 4, 5});
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK(f.engine->getGlobal("is_last").asBool());
    CHECK_FALSE(f.engine->getGlobal("is_first").asBool());
    CHECK_FALSE(f.engine->getGlobalAt("is_last", 0).asBool());
    CHECK(f.engine->getGlobalAt("is_first", 0).asBool());
}

PINE_TEST(Runtime, GlobalValueAtBar) {
    auto f = runScript("cv = close\n", {1, 2, 3, 4});
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_NEAR(f.engine->getGlobalAt("cv", 0).asNumber(), 1.0, 1e-9);
    CHECK_NEAR(f.engine->getGlobalAt("cv", 3).asNumber(), 4.0, 1e-9);
    CHECK(f.engine->getGlobalAt("cv", 99).isNa());
}

PINE_TEST(Runtime, ResetClearsState) {
    auto f = runScript("var count = 0\ncount += 1\n", {1, 1, 1});
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_NEAR(num(*f.engine, "count"), 3.0, 1e-9);
    f.engine->run(makeBars({2, 2}));
    CHECK_NEAR(num(*f.engine, "count"), 2.0, 1e-9);
    CHECK_EQ(f.engine->plots().size(), 0u);
}

PINE_TEST(Runtime, UndefinedIdentifierToleratedWhenNotStrict) {
    EngineOptions options;
    options.strictUndefined = false;
    auto f = runScript("x = missing\n", {1}, options);
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK(na(*f.engine, "x"));
}

PINE_TEST(Compiler, TimeSeriesCannotBeCalled) {
    auto result = compile("//@version=6\nindicator(\"Test\")\nx = time(\"D\")\n", "time.pine");
    CHECK_FALSE(result.ok());
    CHECK(result.diagnostics.hasErrors());
    auto valid = compile("//@version=6\nindicator(\"Test\")\nx = time\nplot(x)\n", "time.pine");
    CHECK(valid.ok());
}

PINE_TEST(Compiler, ReadsVersionAnnotation) {
    auto result = compile("//@version=6\nx = 1\n", "versioned.pine");
    CHECK(result.ok());
    CHECK_EQ(result.version, 6);
    CHECK(result.program != nullptr);
    CHECK_EQ(result.program->version, 6);
}

PINE_TEST(Compiler, MissingVersionOnlyWarns) {
    auto result = compile("x = 1\n", "unversioned.pine");
    CHECK(result.ok());
    CHECK_FALSE(result.diagnostics.hasErrors());
    CHECK(result.diagnostics.warningCount() >= 1);
    CHECK_EQ(result.version, 5);
}

PINE_TEST(Compiler, DuplicateDeclarationIsError) {
    auto result = compile("f() => 1\nf() => 2\n", "duplicate.pine");
    CHECK_FALSE(result.ok());
    CHECK(result.diagnostics.hasErrors());
}

PINE_TEST(Compiler, SyntaxErrorIsReported) {
    auto result = compile("x = \n", "syntax.pine");
    CHECK_FALSE(result.ok());
    CHECK(result.diagnostics.hasErrors());
}

PINE_TEST(Compiler, DuplicateTypeFieldIsError) {
    auto result = compile(
        "type Point\n"
        "    float x = 0.0\n"
        "    float x = 1.0\n",
        "dupfield.pine");
    CHECK_FALSE(result.ok());
    CHECK(result.diagnostics.hasErrors());
}

PINE_TEST(Compiler, VersionWarningForUnsupported) {
    auto result = compile("//@version=4\nx = 1\n", "old.pine");
    CHECK(result.ok());
    CHECK(result.diagnostics.warningCount() >= 1);
}
