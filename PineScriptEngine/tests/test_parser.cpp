#include "test_framework.hpp"

#include <string>

#include "pine/ast.hpp"
#include "pine/parser.hpp"

using namespace pine;

namespace {

ParseResult parse(const std::string& source) {
    Parser parser;
    auto result = parser.parse(source, "test.pine");
    if (result.diagnostics.hasErrors()) result.diagnostics.print(std::cerr);
    return result;
}

const Stmt* stmtAt(const ParseResult& r, std::size_t index) {
    if (!r.program || index >= r.program->statements.size()) return nullptr;
    return r.program->statements[index].get();
}

const Expr* exprOf(const Stmt* s) {
    if (!s) return nullptr;
    if (s->kind == StmtKind::Assign) return s->value.get();
    if (s->kind == StmtKind::ExprStmt) return s->expr.get();
    return nullptr;
}

}  // namespace

PINE_TEST(Parser, Precedence) {
    auto r = parse("x = 1 + 2 * 3\n");
    CHECK(!r.diagnostics.hasErrors());
    auto* s = stmtAt(r, 0);
    CHECK(s != nullptr);
    CHECK_EQ(s->kind, StmtKind::Assign);
    auto* v = exprOf(s);
    CHECK(v != nullptr);
    CHECK_EQ(v->kind, ExprKind::Binary);
    CHECK_EQ(v->text, std::string("+"));
    CHECK_EQ(v->children.size(), 2u);
    CHECK_EQ(v->children[1]->kind, ExprKind::Binary);
    CHECK_EQ(v->children[1]->text, std::string("*"));
}

PINE_TEST(Parser, TernaryAndLogicalPrecedence) {
    auto r = parse("x = a or b and c ? 1 : 2\n");
    CHECK(!r.diagnostics.hasErrors());
    auto* v = exprOf(stmtAt(r, 0));
    CHECK(v != nullptr);
    CHECK_EQ(v->kind, ExprKind::Ternary);
    CHECK_EQ(v->children.size(), 3u);
    CHECK_EQ(v->children[0]->kind, ExprKind::Binary);
    CHECK_EQ(v->children[0]->text, std::string("or"));
}

PINE_TEST(Parser, VarDeclarations) {
    auto r = parse("var float x = 1.5\nvarip int y = 0\nvar z = 2\n");
    CHECK(!r.diagnostics.hasErrors());
    auto* a = stmtAt(r, 0);
    auto* b = stmtAt(r, 1);
    auto* c = stmtAt(r, 2);
    CHECK(a && b && c);
    CHECK_EQ(a->kind, StmtKind::VarDecl);
    CHECK_EQ(a->vars.size(), 1u);
    CHECK(a->vars[0].isVar);
    CHECK(a->vars[0].hasType);
    CHECK_EQ(a->vars[0].type.name, std::string("float"));
    CHECK(b->vars[0].isVarip);
    CHECK(!c->vars[0].hasType);
}

PINE_TEST(Parser, TypedVarDecl) {
    auto r = parse("array<float> xs = array.new<float>(2)\nint[] ys = array.new<int>()\n");
    CHECK(!r.diagnostics.hasErrors());
    auto* a = stmtAt(r, 0);
    auto* b = stmtAt(r, 1);
    CHECK(a && b);
    CHECK_EQ(a->kind, StmtKind::VarDecl);
    CHECK(a->vars[0].hasType);
    CHECK_EQ(a->vars[0].type.name, std::string("array"));
    CHECK_EQ(a->vars[0].type.typeArgs.size(), 1u);
    CHECK(b->vars[0].hasType);
    CHECK(b->vars[0].type.isArray);
}

PINE_TEST(Parser, FunctionDeclarationInline) {
    auto r = parse("add(a, b) => a + b\n");
    CHECK(!r.diagnostics.hasErrors());
    CHECK(r.program->findFunction("add") != nullptr);
    auto* fn = r.program->findFunction("add");
    CHECK(fn != nullptr);
    CHECK_EQ(fn->params.size(), 2u);
    CHECK_EQ(fn->body.size(), 1u);
}

PINE_TEST(Parser, FunctionDeclarationBlock) {
    auto r = parse(
        "float scaled(float x, float k = 2.0) =>\n"
        "    y = x * k\n"
        "    y + 1\n");
    CHECK(!r.diagnostics.hasErrors());
    auto* fn = r.program->findFunction("scaled");
    CHECK(fn != nullptr);
    CHECK(fn->hasReturnType);
    CHECK_EQ(fn->returnType.name, std::string("float"));
    CHECK_EQ(fn->params.size(), 2u);
    CHECK(fn->params[1].defaultValue != nullptr);
    CHECK_EQ(fn->body.size(), 2u);
}

PINE_TEST(Parser, MethodAndExport) {
    auto r = parse(
        "export type Point\n"
        "    float x\n"
        "    float y\n"
        "export method float sum(Point p) =>\n"
        "    p.x + p.y\n");
    CHECK(!r.diagnostics.hasErrors());
    auto* t = r.program->findType("Point");
    CHECK(t != nullptr);
    CHECK_EQ(t->fields.size(), 2u);
    auto* m = r.program->findFunction("sum");
    CHECK(m != nullptr);
    CHECK(m->isMethod);
    CHECK(m->isExport);
}

PINE_TEST(Parser, EnumDeclaration) {
    auto r = parse(
        "enum Signal\n"
        "    buy = \"BUY\"\n"
        "    sell = \"SELL\"\n"
        "    neutral\n");
    CHECK(!r.diagnostics.hasErrors());
    auto* e = r.program->findEnum("Signal");
    CHECK(e != nullptr);
    CHECK_EQ(e->members.size(), 3u);
    CHECK_EQ(e->members[0].value, std::string("BUY"));
    CHECK(!e->members[2].hasValue);
}

PINE_TEST(Parser, IfElseChain) {
    auto r = parse(
        "if close > open\n"
        "    x = 1\n"
        "else if close < open\n"
        "    x = -1\n"
        "else\n"
        "    x = 0\n");
    CHECK(!r.diagnostics.hasErrors());
    auto* s = stmtAt(r, 0);
    CHECK(s != nullptr);
    CHECK_EQ(s->kind, StmtKind::If);
    CHECK(s->hasElse);
    CHECK_EQ(s->thenBody.size(), 1u);
    CHECK_EQ(s->elseBody.size(), 1u);
    CHECK_EQ(s->elseBody[0]->kind, StmtKind::If);
}

PINE_TEST(Parser, ForLoops) {
    auto r = parse(
        "s = 0\n"
        "for i = 0 to 10 by 2\n"
        "    s += i\n"
        "for [i, v] in arr\n"
        "    s += i\n"
        "for v in arr\n"
        "    s += v\n");
    CHECK(!r.diagnostics.hasErrors());
    auto* a = stmtAt(r, 1);
    auto* b = stmtAt(r, 2);
    auto* c = stmtAt(r, 3);
    CHECK(a && b && c);
    CHECK_EQ(a->kind, StmtKind::For);
    CHECK(!a->isForIn);
    CHECK(a->by != nullptr);
    CHECK(b->isForIn);
    CHECK(b->isTupleLoop);
    CHECK_EQ(b->loopVars.size(), 2u);
    CHECK(c->isForIn);
    CHECK(!c->isTupleLoop);
}

PINE_TEST(Parser, WhileAndBreakContinue) {
    auto r = parse(
        "while i < 10\n"
        "    i += 1\n"
        "    if i == 5\n"
        "        break\n"
        "    continue\n");
    CHECK(!r.diagnostics.hasErrors());
    auto* s = stmtAt(r, 0);
    CHECK(s != nullptr);
    CHECK_EQ(s->kind, StmtKind::While);
    CHECK_EQ(s->body.size(), 3u);
}

PINE_TEST(Parser, SwitchExpression) {
    auto r = parse(
        "x = switch signal\n"
        "    \"buy\" => 1\n"
        "    \"sell\" => -1\n"
        "    => 0\n");
    CHECK(!r.diagnostics.hasErrors());
    auto* v = exprOf(stmtAt(r, 0));
    CHECK(v != nullptr);
    CHECK_EQ(v->kind, ExprKind::Switch);
    CHECK_EQ(v->cases.size(), 3u);
    CHECK(v->cases[2].test == nullptr);
}

PINE_TEST(Parser, IfExpression) {
    auto r = parse(
        "x = if close > open\n"
        "    close\n"
        "else\n"
        "    open\n");
    CHECK(!r.diagnostics.hasErrors());
    auto* v = exprOf(stmtAt(r, 0));
    CHECK(v != nullptr);
    CHECK_EQ(v->kind, ExprKind::If);
    CHECK(v->hasElse);
}

PINE_TEST(Parser, GenericCallAndSeriesIndex) {
    auto r = parse("a = array.new<float>(3)\nb = close[1]\nc = arr[0][1]\n");
    CHECK(!r.diagnostics.hasErrors());
    auto* a = exprOf(stmtAt(r, 0));
    auto* b = exprOf(stmtAt(r, 1));
    auto* c = exprOf(stmtAt(r, 2));
    CHECK(a && b && c);
    CHECK_EQ(a->kind, ExprKind::Call);
    CHECK_EQ(a->genericArgs.size(), 1u);
    CHECK_EQ(b->kind, ExprKind::Index);
    CHECK_EQ(b->children[0]->text, std::string("close"));
    CHECK_EQ(c->kind, ExprKind::Index);
    CHECK_EQ(c->children[0]->kind, ExprKind::Index);
}

PINE_TEST(Parser, TupleDestructuring) {
    auto r = parse("[a, b] = [1, 2]\n[c, d] = pair()\n");
    CHECK(!r.diagnostics.hasErrors());
    auto* a = stmtAt(r, 0);
    auto* b = stmtAt(r, 1);
    CHECK(a && b);
    CHECK_EQ(a->kind, StmtKind::TupleAssign);
    CHECK_EQ(a->tupleNames.size(), 2u);
    CHECK_EQ(a->tupleNames[0], std::string("a"));
    CHECK_EQ(b->kind, StmtKind::TupleAssign);
}

PINE_TEST(Parser, OnceBlockAndCondition) {
    auto r = parse(
        "once\n"
        "    x = 1\n"
        "once ready\n"
        "    y = 2\n");
    CHECK(!r.diagnostics.hasErrors());
    auto* a = stmtAt(r, 0);
    auto* b = stmtAt(r, 1);
    CHECK(a && b);
    CHECK_EQ(a->kind, StmtKind::Once);
    CHECK(a->condition == nullptr);
    CHECK(b->condition != nullptr);
}

PINE_TEST(Parser, ImportStatement) {
    auto r = parse("import TradingView/ta/7 as ta\nx = ta.sma(close, 14)\n");
    CHECK(!r.diagnostics.hasErrors());
    auto* s = stmtAt(r, 0);
    CHECK(s != nullptr);
    CHECK_EQ(s->kind, StmtKind::Import);
    CHECK_EQ(s->import.path, std::string("TradingView/ta/7"));
    CHECK_EQ(s->import.alias, std::string("ta"));
}

PINE_TEST(Parser, WrappedExpression) {
    auto r = parse(
        "x = (1 +\n"
        "     2)\n"
        "y = 1 +\n"
        "    2\n");
    CHECK(!r.diagnostics.hasErrors());
    CHECK_EQ(r.program->statements.size(), 2u);
}

PINE_TEST(Parser, ContextualTypeAsIdentifier) {
    auto r = parse("type = 1\nx = type + 2\n");
    CHECK(!r.diagnostics.hasErrors());
    auto* s = stmtAt(r, 0);
    CHECK(s != nullptr);
    CHECK_EQ(s->kind, StmtKind::Assign);
}

PINE_TEST(Parser, UdtConstruction) {
    auto r = parse(
        "type Point\n"
        "    float x = 0.0\n"
        "    float y = 0.0\n"
        "p = Point.new(x = 1.0, y = 2.0)\n");
    CHECK(!r.diagnostics.hasErrors());
    CHECK(r.program->findType("Point") != nullptr);
    auto* v = exprOf(stmtAt(r, 1));
    CHECK(v != nullptr);
    CHECK_EQ(v->kind, ExprKind::Call);
    CHECK_EQ(v->args.size(), 2u);
}
