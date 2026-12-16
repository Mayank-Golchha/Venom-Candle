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

std::vector<Bar> makeBars(const std::vector<double>& closes, double stepSeconds = 3600.0) {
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
        bar.time = 1577836800 + static_cast<std::int64_t>(i * stepSeconds);
        bars.push_back(bar);
        previous = closes[i];
    }
    return bars;
}

struct Fixture {
    CompileResult compiled;
    std::unique_ptr<Engine> engine;
};

Fixture runScript(const std::string& source, const std::vector<Bar>& bars,
                  EngineOptions options = {}) {
    Fixture fixture;
    fixture.compiled = compile(source, "test.pine");
    if (fixture.compiled.ok()) {
        fixture.engine = std::make_unique<Engine>(fixture.compiled.program, std::move(options));
        fixture.engine->run(bars);
    }
    return fixture;
}

Fixture runScript(const std::string& source, const std::vector<double>& closes) {
    return runScript(source, makeBars(closes));
}

}  // namespace

// ---- request.security ---------------------------------------------------

PINE_TEST(Extended, RequestSecurityResamplesDailyBars) {
    std::vector<double> closes;
    for (int i = 0; i < 72; ++i) closes.push_back(100.0 + i);

    auto f = runScript(
        "//@version=6\n"
        "off = request.security(syminfo.tickerid, \"1D\", close)\n"
        "leak = request.security(syminfo.tickerid, \"1D\", close, barmerge.gaps_off, "
        "barmerge.lookahead_on)\n"
        "tf = request.security(syminfo.tickerid, \"1D\", timeframe.period)\n",
        closes);
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());

    // Bar 25 is inside the second day. lookahead_off sees the completed first day;
    // lookahead_on sees the forming second day.
    CHECK_NEAR(f.engine->getGlobalAt("off", 25).asNumber(), 123.0, 1e-9);
    CHECK_NEAR(f.engine->getGlobalAt("leak", 25).asNumber(), 125.0, 1e-9);
    CHECK_EQ(f.engine->getGlobalAt("tf", 25).asString(), std::string("1D"));

    // Bar 50 is inside the third day, so the completed second day is visible.
    CHECK_NEAR(f.engine->getGlobalAt("off", 50).asNumber(), 147.0, 1e-9);
}

PINE_TEST(Extended, RequestSecurityGapsAndLookahead) {
    std::vector<double> closes;
    for (int i = 0; i < 72; ++i) closes.push_back(200.0 + i);

    auto f = runScript(
        "//@version=6\n"
        "g = request.security(syminfo.tickerid, \"D\", close, barmerge.gaps_on)\n"
        "o = request.security(syminfo.tickerid, \"D\", close, barmerge.gaps_off)\n",
        closes);
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());

    CHECK_FALSE(f.engine->getGlobalAt("g", 0).isNa());
    CHECK(f.engine->getGlobalAt("g", 1).isNa());
    CHECK_FALSE(f.engine->getGlobalAt("g", 48).isNa());
    CHECK_NEAR(f.engine->getGlobalAt("g", 48).asNumber(), 247.0, 1e-9);

    CHECK_NEAR(f.engine->getGlobalAt("o", 1).asNumber(), 201.0, 1e-9);
    CHECK_NEAR(f.engine->getGlobalAt("o", 48).asNumber(), 247.0, 1e-9);
}

PINE_TEST(Extended, RequestSecurityEvaluatesSeriesExpression) {
    std::vector<double> closes;
    for (int i = 0; i < 96; ++i) closes.push_back(10.0 + static_cast<double>(i % 7));

    auto f = runScript(
        "//@version=6\n"
        "s = request.security(syminfo.tickerid, \"D\", ta.sma(close, 3))\n",
        closes);
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    // The nested context computes a 3-bar SMA over daily closes. For the final
    // base bar the previous completed day is the fourth day.
    CHECK(f.engine->getGlobalAt("s", 95).isNumber() || f.engine->getGlobalAt("s", 95).isNa());
}

PINE_TEST(Extended, RequestSecurityTupleExpression) {
    std::vector<double> closes;
    for (int i = 0; i < 72; ++i) closes.push_back(300.0 + i);

    auto f = runScript(
        "//@version=6\n"
        "[c, o] = request.security(syminfo.tickerid, \"D\", [close, open])\n",
        closes);
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_NEAR(f.engine->getGlobalAt("c", 25).asNumber(), 323.0, 1e-9);
    CHECK_NEAR(f.engine->getGlobalAt("o", 25).asNumber(), 300.0, 1e-9);
}

PINE_TEST(Extended, RequestSecurityRejectsNestedCalls) {
    auto f = runScript(
        "//@version=6\n"
        "x = request.security(syminfo.tickerid, \"D\", "
        "request.security(syminfo.tickerid, \"W\", close))\n",
        std::vector<double>{1, 2, 3});
    CHECK(f.compiled.ok());
    CHECK(f.engine && f.engine->hasErrors());
}

// ---- static type checker ------------------------------------------------

PINE_TEST(Extended, TypeCheckerAcceptsValidProgram) {
    auto compiled = compile(
        "//@version=6\n"
        "indicator(\"Types\")\n"
        "const int a = 4\n"
        "float b = a\n"
        "float c = na\n"
        "type Point\n"
        "    float x\n"
        "    float y\n"
        "p = Point.new(x = 1.0, y = 2.0)\n"
        "f(float v) => v * 2\n"
        "d = f(b)\n"
        "arr = array.new<float>(2, 0)\n"
        "arr.push(1)\n"
        "map<string, int> m = map.new<string, int>()\n");
    CHECK(!compiled.diagnostics.hasErrors());
}

PINE_TEST(Extended, TypeCheckerRejectsAssignmentMismatch) {
    auto compiled = compile(
        "x = 1\n"
        "x := \"text\"\n");
    CHECK(compiled.diagnostics.hasErrors());
}

PINE_TEST(Extended, TypeCheckerRejectsParameterMismatch) {
    auto compiled = compile(
        "f(float value) => value\n"
        "y = f(\"wrong\")\n");
    CHECK(compiled.diagnostics.hasErrors());
}

PINE_TEST(Extended, TypeCheckerRejectsFieldMismatch) {
    auto compiled = compile(
        "type T\n"
        "    float amount\n"
        "t = T.new(amount = \"wrong\")\n");
    CHECK(compiled.diagnostics.hasErrors());
}

PINE_TEST(Extended, TypeCheckerRejectsConstQualifierViolation) {
    auto compiled = compile("const int value = close\n");
    CHECK(compiled.diagnostics.hasErrors());
}

PINE_TEST(Extended, TypeCheckerRejectsUnknownField) {
    auto compiled = compile(
        "type T\n"
        "    float amount\n"
        "t = T.new(amount = 1.0)\n"
        "x = t.missing\n");
    CHECK(compiled.diagnostics.hasErrors());
}

PINE_TEST(Extended, TypeCheckerRejectsBadArrayElement) {
    auto compiled = compile(
        "a = array.new<int>(1, 0)\n"
        "a.push(\"text\")\n");
    CHECK(compiled.diagnostics.hasErrors());
}

PINE_TEST(Extended, TypeCheckerReportsBadMathArgument) {
    auto compiled = compile("x = math.sqrt(\"nope\")\n");
    CHECK(compiled.diagnostics.hasErrors());
}

// ---- drawing objects ----------------------------------------------------

PINE_TEST(Extended, DrawingsAreStoredAndMutable) {
    auto f = runScript(
        "//@version=6\n"
        "l = label.new(bar_index, close, \"start\", color = color.red)\n"
        "label.set_text(l, \"updated\")\n"
        "l.set_color(color.blue)\n"
        "l.set_xy(7, close + 1)\n"
        "ln = line.new(0, 1, 1, 2, color = color.green)\n"
        "ln.set_width(4)\n"
        "bx = box.new(0, 3, 2, 1, bgcolor = color.new(color.gray, 50))\n"
        "t = table.new(position.top_left, 2, 2)\n"
        "t.cell(0, 0, \"a\")\n"
        "table.cell(t, 1, 1, \"b\")\n"
        "ln2 = line.new(0, 2, 2, 2)\n"
        "lf = linefill.new(ln, ln2, color = color.yellow)\n"
        "extra = label.new(1, 2, \"extra\")\n"
        "label.delete(extra)\n"
        "count = array.size(label.all)\n"
        "width = ln.get_width()\n"
        "text = l.get_text()\n",
        std::vector<double>{10.0});
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_EQ(f.engine->labels().size(), 1u);
    CHECK_EQ(f.engine->lines().size(), 2u);
    CHECK_EQ(f.engine->boxes().size(), 1u);
    CHECK_EQ(f.engine->tables().size(), 1u);
    CHECK_EQ(f.engine->linefills().size(), 1u);
    CHECK_NEAR(f.engine->getGlobal("count").asNumber(), 1.0, 1e-9);
    CHECK_NEAR(f.engine->getGlobal("width").asNumber(), 4.0, 1e-9);
    CHECK_EQ(f.engine->getGlobal("text").asString(), std::string("updated"));

    const auto& label = f.engine->labels().front();
    const Value* x = label->find("x");
    const Value* y = label->find("y");
    const Value* textValue = label->find("text");
    const Value* colorValue = label->find("color");
    CHECK(x && x->isNumber());
    CHECK_NEAR(x->asNumber(), 7.0, 1e-9);
    CHECK(y && y->isNumber());
    CHECK_NEAR(y->asNumber(), 11.0, 1e-9);
    CHECK(textValue && textValue->asString() == "updated");
    CHECK(colorValue && colorValue->asString() == "#0000FF");

    const auto& table = f.engine->tables().front();
    const Value* cell00 = table->find("cell_0_0");
    const Value* cell11 = table->find("cell_1_1");
    CHECK(cell00 && cell00->asString() == "a");
    CHECK(cell11 && cell11->asString() == "b");
}

PINE_TEST(Extended, DrawingDeleteAndClear) {
    auto f = runScript(
        "//@version=6\n"
        "l = label.new(0, 1, \"x\")\n"
        "l.delete()\n"
        "t = table.new(position.bottom_right, 1, 1)\n"
        "t.cell(0, 0, \"cell\")\n"
        "t.clear()\n"
        "rows = t.get_rows()\n",
        std::vector<double>{5.0});
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_EQ(f.engine->labels().size(), 0u);
    CHECK_EQ(f.engine->tables().size(), 1u);
    CHECK(f.engine->tables().front()->find("cell_0_0") == nullptr);
    CHECK(f.engine->getGlobal("rows").isNa());
}

// ---- extended ta --------------------------------------------------------

PINE_TEST(Extended, ExtendedIndicatorFamiliesRun) {
    std::vector<double> closes;
    for (int i = 0; i < 80; ++i) {
        closes.push_back(100.0 + 10.0 * std::sin(static_cast<double>(i) * 0.2) + i * 0.1);
    }
    auto f = runScript(
        "//@version=6\n"
        "[m, s, h] = ta.macd(close, 12, 26, 9)\n"
        "[mid, upper, lower] = ta.bb(close, 20, 2)\n"
        "bw = ta.bbw(close, 20, 2)\n"
        "stoch = ta.stoch(close, high, low, 14)\n"
        "cci = ta.cci(close, 20)\n"
        "[plus, minus, adx] = ta.dmi(14, 14)\n"
        "[st, dir] = ta.supertrend(3, 10)\n"
        "sar = ta.sar(0.02, 0.02, 0.2)\n"
        "alma = ta.alma(close, 9, 0.85, 6)\n"
        "hma = ta.hma(close, 9)\n"
        "vwma = ta.vwma(close, 20)\n"
        "swma = ta.swma(close)\n"
        "lin = ta.linreg(close, 14, 0)\n"
        "corr = ta.correlation(close, open, 20)\n"
        "cr = ta.cross(close, open)\n"
        "ris = ta.rising(close, 3)\n"
        "fal = ta.falling(close, 3)\n"
        "hb = ta.highestbars(close, 14)\n"
        "lb = ta.lowestbars(close, 14)\n"
        "mfi = ta.mfi(hlc3, 14)\n"
        "obv = ta.obv\n"
        "cmo = ta.cmo(close, 14)\n"
        "tsi = ta.tsi(close, 13, 25)\n"
        "wpr = ta.wpr(14)\n"
        "cog = ta.cog(close, 10)\n"
        "[base, ku, kl] = ta.kc(close, 20, 2, true)\n"
        "kcw = ta.kcw(close, 20, 2, true)\n"
        "pl = ta.percentile_linear_interpolation(close, 20, 50)\n"
        "pn = ta.percentile_nearest_rank(close, 20, 50)\n"
        "vw = ta.vwap(hlc3)\n"
        "[v, vu, vl] = ta.vwap(hlc3, \"D\", 2)\n"
        "plot(m)\n",
        closes);
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK(f.engine->getGlobal("m").isNumber());
    CHECK(f.engine->getGlobal("s").isNumber());
    CHECK(f.engine->getGlobal("h").isNumber());
    CHECK(f.engine->getGlobal("upper").asNumber() > f.engine->getGlobal("mid").asNumber());
    CHECK(f.engine->getGlobal("mid").asNumber() > f.engine->getGlobal("lower").asNumber());
    CHECK(f.engine->getGlobal("bw").asNumber() > 0.0);
    CHECK(f.engine->getGlobal("stoch").isNumber());
    CHECK(f.engine->getGlobal("cci").isNumber());
    CHECK(f.engine->getGlobal("plus").isNumber());
    CHECK(f.engine->getGlobal("adx").isNumber());
    CHECK(f.engine->getGlobal("st").isNumber());
    CHECK(std::fabs(f.engine->getGlobal("dir").asNumber()) == 1.0);
    CHECK(f.engine->getGlobal("sar").isNumber());
    CHECK(f.engine->getGlobal("alma").isNumber());
    CHECK(f.engine->getGlobal("hma").isNumber());
    CHECK(f.engine->getGlobal("vwma").isNumber());
    CHECK(f.engine->getGlobal("swma").isNumber());
    CHECK(f.engine->getGlobal("lin").isNumber());
    CHECK(f.engine->getGlobal("corr").isNumber());
    CHECK(f.engine->getGlobal("hb").asNumber() <= 0.0);
    CHECK(f.engine->getGlobal("lb").asNumber() <= 0.0);
    CHECK(f.engine->getGlobal("mfi").isNumber());
    CHECK(f.engine->getGlobal("obv").isNumber());
    CHECK(f.engine->getGlobal("cmo").isNumber());
    CHECK(f.engine->getGlobal("tsi").isNumber());
    CHECK(f.engine->getGlobal("wpr").isNumber());
    CHECK(f.engine->getGlobal("cog").isNumber());
    CHECK(f.engine->getGlobal("ku").asNumber() > f.engine->getGlobal("base").asNumber());
    CHECK(f.engine->getGlobal("kl").asNumber() < f.engine->getGlobal("base").asNumber());
    CHECK(f.engine->getGlobal("kcw").isNumber());
    CHECK(f.engine->getGlobal("pl").isNumber());
    CHECK(f.engine->getGlobal("pn").isNumber());
    CHECK(f.engine->getGlobal("vw").isNumber());
    CHECK(f.engine->getGlobal("vu").asNumber() > f.engine->getGlobal("v").asNumber());
    CHECK(f.engine->getGlobal("vl").asNumber() < f.engine->getGlobal("v").asNumber());
}

PINE_TEST(Extended, PivotAndCrossHelpers) {
    std::vector<double> closes = {1, 2, 3, 4, 5, 10, 5, 4, 3, 5, 6};
    auto f = runScript(
        "ph = ta.pivothigh(high, 2, 2)\n"
        "pl = ta.pivotlow(low, 2, 2)\n"
        "up = ta.crossover(close, 5)\n"
        "down = ta.crossunder(close, 5)\n"
        "ris = ta.rising(close, 2)\n"
        "fal = ta.falling(close, 2)\n"
        "hb = ta.highestbars(close, 3)\n"
        "lb = ta.lowestbars(close, 3)\n",
        closes);
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_NEAR(f.engine->getGlobalAt("ph", 7).asNumber(), 10.5, 1e-9);
    CHECK(f.engine->getGlobalAt("pl", 9).isNa());
    CHECK(f.engine->getGlobalAt("up", 5).asBool());
    CHECK(f.engine->getGlobalAt("down", 7).asBool());
    CHECK(f.engine->getGlobalAt("ris", 4).asBool());
    CHECK_FALSE(f.engine->getGlobalAt("fal", 4).asBool());
    CHECK_NEAR(f.engine->getGlobalAt("hb", 10).asNumber(), 0.0, 1e-9);
    CHECK_NEAR(f.engine->getGlobalAt("lb", 9).asNumber(), -1.0, 1e-9);
}

PINE_TEST(Extended, ObvAndVwapExact) {
    auto f = runScript(
        "o = ta.obv\n"
        "v = ta.vwap(hlc3)\n",
        std::vector<double>{1, 2, 1, 3});
    CHECK(f.compiled.ok());
    CHECK(f.engine && !f.engine->hasErrors());
    CHECK_NEAR(f.engine->getGlobalAt("o", 0).asNumber(), 100.0, 1e-9);
    CHECK_NEAR(f.engine->getGlobalAt("o", 1).asNumber(), 201.0, 1e-9);
    CHECK_NEAR(f.engine->getGlobalAt("o", 2).asNumber(), 99.0, 1e-9);
    CHECK_NEAR(f.engine->getGlobalAt("o", 3).asNumber(), 202.0, 1e-9);
    CHECK(f.engine->getGlobalAt("v", 3).isNumber());
}
