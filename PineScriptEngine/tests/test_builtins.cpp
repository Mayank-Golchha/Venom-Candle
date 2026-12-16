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

PINE_TEST(Builtins, TaSma) {
    auto f = runScript("v = ta.sma(close, 3)\n", {1, 2, 3, 4, 5});
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK(f.engine->getGlobalAt("v", 0).isNa());
    CHECK(f.engine->getGlobalAt("v", 1).isNa());
    CHECK_NEAR(f.engine->getGlobalAt("v", 2).asNumber(), 2.0, 1e-9);
    CHECK_NEAR(f.engine->getGlobalAt("v", 3).asNumber(), 3.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "v"), 4.0, 1e-9);
}

PINE_TEST(Builtins, TaEma) {
    auto f = runScript("v = ta.ema(close, 3)\n", {1, 2, 3, 4, 5, 6});
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK(f.engine->getGlobalAt("v", 1).isNa());
    CHECK_NEAR(f.engine->getGlobalAt("v", 2).asNumber(), 2.0, 1e-9);
    CHECK_NEAR(f.engine->getGlobalAt("v", 3).asNumber(), 3.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "v"), 5.0, 1e-9);
}

PINE_TEST(Builtins, TaWma) {
    auto f = runScript("v = ta.wma(close, 3)\n", {1, 2, 3, 4, 5});
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_NEAR(f.engine->getGlobalAt("v", 2).asNumber(), 14.0 / 6.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "v"), 26.0 / 6.0, 1e-9);
}

PINE_TEST(Builtins, TaRsi) {
    auto f = runScript("v = ta.rsi(close, 3)\n", {1, 2, 3, 4, 5});
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK(f.engine->getGlobalAt("v", 2).isNa());
    CHECK_NEAR(f.engine->getGlobalAt("v", 3).asNumber(), 100.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "v"), 100.0, 1e-9);
}

PINE_TEST(Builtins, TaAtrAndTr) {
    auto f = runScript(
        "a = ta.atr(2)\n"
        "t = ta.tr\n",
        {1, 2, 3, 4});
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK(f.engine->getGlobalAt("a", 0).isNa());
    CHECK(f.engine->getGlobalAt("a", 1).isNumber());
    CHECK(num(*f.engine, "a") > 1.0);
    CHECK_NEAR(num(*f.engine, "t"), 2.0, 1e-9);
}

PINE_TEST(Builtins, TaCrossoverAndCrossunder) {
    auto f = runScript(
        "up = ta.crossover(close, 2)\n"
        "down = ta.crossunder(close, 2)\n",
        {1, 3, 4, 1});
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_FALSE(f.engine->getGlobalAt("up", 0).asBool());
    CHECK(f.engine->getGlobalAt("up", 1).asBool());
    CHECK_FALSE(f.engine->getGlobalAt("up", 2).asBool());
    CHECK(f.engine->getGlobalAt("down", 3).asBool());
}

PINE_TEST(Builtins, TaChangeAndRoc) {
    auto f = runScript(
        "d = ta.change(close, 1)\n"
        "r = ta.roc(close, 1)\n",
        {1, 2, 4, 8});
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_NEAR(num(*f.engine, "d"), 4.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "r"), 100.0, 1e-9);
}

PINE_TEST(Builtins, TaHighestLowest) {
    auto f = runScript(
        "h = ta.highest(close, 3)\n"
        "l = ta.lowest(close, 3)\n",
        {2, 1, 4, 3, 5});
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK(f.engine->getGlobalAt("h", 1).isNa());
    CHECK_NEAR(f.engine->getGlobalAt("h", 2).asNumber(), 4.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "h"), 5.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "l"), 3.0, 1e-9);
}

PINE_TEST(Builtins, TaStdevVarianceDevMedian) {
    auto f = runScript(
        "sd = ta.stdev(close, 4)\n"
        "vr = ta.variance(close, 4)\n"
        "dv = ta.dev(close, 4)\n"
        "md = ta.median(close, 4)\n",
        {1, 2, 3, 4});
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_NEAR(num(*f.engine, "sd"), std::sqrt(1.25), 1e-9);
    CHECK_NEAR(num(*f.engine, "vr"), 1.25, 1e-9);
    CHECK_NEAR(num(*f.engine, "dv"), 1.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "md"), 2.5, 1e-9);
}

PINE_TEST(Builtins, TaCumBarssinceAndValuewhen) {
    auto f = runScript(
        "var n = 0\n"
        "n += 1\n"
        "c = ta.cum(2)\n"
        "bs = ta.barssince(n == 3)\n"
        "vw = ta.valuewhen(n == 2, close, 0)\n",
        {10, 20, 30, 40, 50});
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_NEAR(num(*f.engine, "c"), 10.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "bs"), 2.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "vw"), 20.0, 1e-9);
}

PINE_TEST(Builtins, MathUnaryAndBinary) {
    auto f = runScript(
        "a = math.abs(-3)\n"
        "b = math.sqrt(16)\n"
        "c = math.pow(2, 10)\n"
        "d = math.round(2.567, 2)\n"
        "e = math.min(3, 1, 2)\n"
        "f = math.max(3, 1, 2)\n"
        "g = math.floor(2.9)\n"
        "h = math.ceil(2.1)\n"
        "i = math.sign(-5)\n"
        "j = math.log(math.exp(1))\n"
        "k = math.isfinite(1)\n"
        "l = math.isnan(na)\n"
        "m = math.todegrees(math.pi)\n"
        "n = math.atan2(1, 1)\n");
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_NEAR(num(*f.engine, "a"), 3.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "b"), 4.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "c"), 1024.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "d"), 2.57, 1e-9);
    CHECK_NEAR(num(*f.engine, "e"), 1.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "f"), 3.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "g"), 2.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "h"), 3.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "i"), -1.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "j"), 1.0, 1e-9);
    CHECK(f.engine->getGlobal("k").asBool());
    CHECK(f.engine->getGlobal("l").asBool());
    CHECK_NEAR(num(*f.engine, "m"), 180.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "n"), std::atan2(1.0, 1.0), 1e-9);
}

PINE_TEST(Builtins, MathSumRolling) {
    auto f = runScript("s = math.sum(close, 3)\n", {1, 2, 3, 4, 5});
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK(f.engine->getGlobalAt("s", 1).isNa());
    CHECK_NEAR(f.engine->getGlobalAt("s", 2).asNumber(), 6.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "s"), 12.0, 1e-9);
}

PINE_TEST(Builtins, ArrayFunctions) {
    auto f = runScript(
        "a = array.new<int>(3, 0)\n"
        "array.set(a, 0, 10)\n"
        "array.push(a, 20)\n"
        "array.insert(a, 1, 5)\n"
        "array.remove(a, 3)\n"
        "s = array.size(a)\n"
        "v0 = array.get(a, 0)\n"
        "total = array.sum(a)\n"
        "idx = array.indexof(a, 5)\n"
        "has = array.includes(a, 20)\n"
        "sub = array.slice(a, 0, 2)\n"
        "joined = array.join(sub, \"-\")\n"
        "rev = array.copy(a)\n"
        "array.reverse(rev)\n"
        "rev0 = array.get(rev, 0)\n"
        "concat = array.concat(sub, rev)\n"
        "concatSize = array.size(concat)\n");
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_NEAR(num(*f.engine, "s"), 4.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "v0"), 10.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "total"), 35.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "idx"), 1.0, 1e-9);
    CHECK(f.engine->getGlobal("has").asBool());
    CHECK_EQ(f.engine->getGlobal("joined").asString(), std::string("10-5"));
    CHECK_NEAR(num(*f.engine, "rev0"), 20.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "concatSize"), 6.0, 1e-9);
}

PINE_TEST(Builtins, ArrayMethods) {
    auto f = runScript(
        "a = array.from(3, 1, 2)\n"
        "a.sort()\n"
        "first = a.get(0)\n"
        "n = a.size()\n"
        "a.push(9)\n"
        "n2 = a.size()\n");
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_NEAR(num(*f.engine, "first"), 1.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "n"), 3.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "n2"), 4.0, 1e-9);
}

PINE_TEST(Builtins, StringFunctions) {
    auto f = runScript(
        "t = str.trim(\"  Pine  \")\n"
        "up = str.upper(t)\n"
        "low = str.lower(t)\n"
        "len = str.length(t)\n"
        "sub = str.substring(\"TradingView\", 0, 7)\n"
        "has = str.contains(\"abc\", \"b\")\n"
        "sw = str.startswith(\"abc\", \"a\")\n"
        "ew = str.endswith(\"abc\", \"c\")\n"
        "rep = str.replace(\"a-b-a\", \"a\", \"x\")\n"
        "repAll = str.replace_all(\"a-b-a\", \"a\", \"x\")\n"
        "parts = str.split(\"a,b,c\", \",\")\n"
        "p1 = str.char_at(\"Pine\", 1)\n"
        "fmt = str.format(\"{0} {1}\", \"hi\", 42)\n"
        "num = str.tonumber(\"3.5\")\n"
        "ts = str.tostring(3.14159, \"#.##\")\n"
        "nparts = array.size(parts)\n");
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_EQ(f.engine->getGlobal("t").asString(), std::string("Pine"));
    CHECK_EQ(f.engine->getGlobal("up").asString(), std::string("PINE"));
    CHECK_EQ(f.engine->getGlobal("low").asString(), std::string("pine"));
    CHECK_NEAR(num(*f.engine, "len"), 4.0, 1e-9);
    CHECK_EQ(f.engine->getGlobal("sub").asString(), std::string("Trading"));
    CHECK(f.engine->getGlobal("has").asBool());
    CHECK(f.engine->getGlobal("sw").asBool());
    CHECK(f.engine->getGlobal("ew").asBool());
    CHECK_EQ(f.engine->getGlobal("rep").asString(), std::string("x-b-a"));
    CHECK_EQ(f.engine->getGlobal("repAll").asString(), std::string("x-b-x"));
    CHECK_NEAR(num(*f.engine, "nparts"), 3.0, 1e-9);
    CHECK_EQ(f.engine->getGlobal("p1").asString(), std::string("i"));
    CHECK_EQ(f.engine->getGlobal("fmt").asString(), std::string("hi 42"));
    CHECK_NEAR(num(*f.engine, "num"), 3.5, 1e-9);
    CHECK_EQ(f.engine->getGlobal("ts").asString(), std::string("3.14"));
}

PINE_TEST(Builtins, ColorFunctions) {
    auto f = runScript(
        "c1 = color.new(\"#FF0000\", 0)\n"
        "c2 = color.rgb(0, 128, 255)\n"
        "c3 = color.new(color.red, 100)\n"
        "c4 = color.new(\"#00FF00\", 50)\n");
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_EQ(f.engine->getGlobal("c1").asString(), std::string("#FF0000FF"));
    CHECK_EQ(f.engine->getGlobal("c2").asString(), std::string("#0080FF"));
    CHECK_EQ(f.engine->getGlobal("c3").asString(), std::string("#FF000000"));
    CHECK_EQ(f.engine->getGlobal("c4").asString(), std::string("#00FF0080"));
}

PINE_TEST(Builtins, InputOverrides) {
    EngineOptions options;
    options.inputs["Size"] = Value::number(5);
    options.inputs["Threshold"] = Value::number(2.25);
    options.inputs["Name"] = Value::string("abc");
    options.inputs["Enable"] = Value::boolean(true);
    auto f = runScript(
        "a = input.int(10, \"Size\")\n"
        "b = input.float(1.5, title=\"Threshold\")\n"
        "c = input.string(\"x\", \"Name\")\n"
        "d = input.bool(false, \"Enable\")\n"
        "e = input.int(7, \"Missing\")\n",
        {1}, options);
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_NEAR(num(*f.engine, "a"), 5.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "b"), 2.25, 1e-9);
    CHECK_EQ(f.engine->getGlobal("c").asString(), std::string("abc"));
    CHECK(f.engine->getGlobal("d").asBool());
    CHECK_NEAR(num(*f.engine, "e"), 7.0, 1e-9);
}

PINE_TEST(Builtins, TimeFunctions) {
    auto f = runScript(
        "y = year\n"
        "mo = month\n"
        "d = dayofmonth\n"
        "h = hour\n"
        "wd = dayofweek\n",
        {1, 2, 3, 4, 5});
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_NEAR(num(*f.engine, "y"), 2020.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "mo"), 1.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "d"), 1.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "h"), 4.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "wd"), 4.0, 1e-9);  // 2020-01-01 was a Wednesday
}

PINE_TEST(Builtins, NzAndNa) {
    auto f = runScript(
        "a = nz(na, 7)\n"
        "b = nz(na)\n"
        "c = nz(3, 7)\n"
        "d = na(na)\n"
        "e = na(1)\n"
        "g = na\n"
        "h = nz(g, 9)\n");
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_NEAR(num(*f.engine, "a"), 7.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "b"), 0.0, 1e-9);
    CHECK_NEAR(num(*f.engine, "c"), 3.0, 1e-9);
    CHECK(f.engine->getGlobal("d").asBool());
    CHECK_FALSE(f.engine->getGlobal("e").asBool());
    CHECK(na(*f.engine, "g"));
    CHECK_NEAR(num(*f.engine, "h"), 9.0, 1e-9);
}

PINE_TEST(Builtins, AlertRecords) {
    auto f = runScript(
        "alert(\"hello\", alert.freq_once_per_bar)\n"
        "alertcondition(close > 0, \"Up\", \"close up\")\n",
        {1, 2, 3});
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_EQ(f.engine->alerts().size(), 6u);
    CHECK_EQ(f.engine->alerts().front().message, std::string("hello"));
    CHECK_EQ(f.engine->alerts()[1].message, std::string("close up"));
}

PINE_TEST(Builtins, PlotShapeAndBgcolorHline) {
    auto f = runScript(
        "plotshape(close > 2, title=\"Sig\", style=shape.circle, location=location.abovebar)\n"
        "bgcolor(color.new(color.blue, 80))\n"
        "hline(2.5, \"Mid\", color.gray)\n",
        {1, 2, 3});
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_EQ(f.engine->plots().size(), 9u);
    CHECK_EQ(f.engine->plots().front().kind, std::string("plotshape"));
    CHECK_EQ(f.engine->plots().front().title, std::string("Sig"));
    CHECK_EQ(f.engine->plots().front().style, std::string("circle"));
    CHECK_EQ(f.engine->plots()[1].kind, std::string("bgcolor"));
    CHECK_EQ(f.engine->plots()[2].kind, std::string("hline"));
    CHECK_NEAR(f.engine->plots()[2].value.asNumber(), 2.5, 1e-9);
}

PINE_TEST(Builtins, PlotPositionalArguments) {
    auto f = runScript("plot(close, \"Price\", color.red, 2, plot.style_linebr)\n", {1, 2, 3});
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    const PlotRecord& last = f.engine->plots().back();
    CHECK_EQ(last.title, std::string("Price"));
    CHECK_EQ(last.color.asString(), std::string("#FF0000"));
    CHECK_EQ(last.linewidth, 2);
    CHECK_EQ(last.style, std::string("linebr"));
}

PINE_TEST(Builtins, RequestSecurityPassesThrough) {
    auto f = runScript(
        "r = request.security(\"BTCUSD\", \"1D\", close)\n",
        {1, 2, 3});
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_NEAR(num(*f.engine, "r"), 3.0, 1e-9);
}

PINE_TEST(Builtins, RuntimeErrorStopsEngine) {
    auto f = runScript("x = 1\nruntime.error(\"boom\")\n");
    CHECK(f.compiled.ok());
    CHECK(f.engine != nullptr);
    CHECK(f.engine->hasErrors());
    CHECK(f.engine->stopped());
    CHECK(f.engine->diagnostics().all().back().message.find("boom") != std::string::npos);
}

PINE_TEST(Builtins, SyminfoAndTimeframeConstants) {
    EngineOptions options;
    options.symbol = "AAPL";
    options.timeframe = "1D";
    auto f = runScript(
        "t = syminfo.ticker\n"
        "tf = timeframe.period\n"
        "daily = timeframe.isdaily\n"
        "tick = syminfo.mintick\n",
        {1}, options);
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_EQ(f.engine->getGlobal("t").asString(), std::string("AAPL"));
    CHECK_EQ(f.engine->getGlobal("tf").asString(), std::string("1D"));
    CHECK(f.engine->getGlobal("daily").asBool());
    CHECK_NEAR(num(*f.engine, "tick"), 0.01, 1e-9);
}

PINE_TEST(Builtins, FixnanCarriesForward) {
    auto f = runScript(
        "f = fixnan(close[1])\n",
        {1, 2, 3});
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_NEAR(num(*f.engine, "f"), 2.0, 1e-9);
}
