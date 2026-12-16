#include "pine/ast.hpp"

#include <sstream>

namespace pine {

std::string TypeSpec::toString() const {
    std::string out = name;
    if (!typeArgs.empty()) {
        out += '<';
        for (std::size_t i = 0; i < typeArgs.size(); ++i) {
            if (i) out += ", ";
            out += typeArgs[i].toString();
        }
        out += '>';
    }
    if (isArray) out += "[]";
    return out;
}

const char* exprKindName(ExprKind kind) {
    switch (kind) {
        case ExprKind::Number: return "Number";
        case ExprKind::String: return "String";
        case ExprKind::Color: return "Color";
        case ExprKind::Boolean: return "Boolean";
        case ExprKind::Na: return "Na";
        case ExprKind::Identifier: return "Identifier";
        case ExprKind::Array: return "Array";
        case ExprKind::Unary: return "Unary";
        case ExprKind::Binary: return "Binary";
        case ExprKind::Ternary: return "Ternary";
        case ExprKind::Call: return "Call";
        case ExprKind::Member: return "Member";
        case ExprKind::Index: return "Index";
        case ExprKind::If: return "If";
        case ExprKind::Switch: return "Switch";
        case ExprKind::For: return "For";
        case ExprKind::While: return "While";
    }
    return "?";
}

const char* stmtKindName(StmtKind kind) {
    switch (kind) {
        case StmtKind::Import: return "Import";
        case StmtKind::EnumDecl: return "EnumDecl";
        case StmtKind::TypeDecl: return "TypeDecl";
        case StmtKind::FunctionDecl: return "FunctionDecl";
        case StmtKind::VarDecl: return "VarDecl";
        case StmtKind::Assign: return "Assign";
        case StmtKind::ExprStmt: return "ExprStmt";
        case StmtKind::If: return "If";
        case StmtKind::For: return "For";
        case StmtKind::While: return "While";
        case StmtKind::Break: return "Break";
        case StmtKind::Continue: return "Continue";
        case StmtKind::Once: return "Once";
        case StmtKind::TupleAssign: return "TupleAssign";
        case StmtKind::Block: return "Block";
    }
    return "?";
}

const FunctionDecl* Program::findFunction(const std::string& name) const {
    auto it = functions.find(name);
    return it == functions.end() ? nullptr : it->second.get();
}

const TypeDecl* Program::findType(const std::string& name) const {
    auto it = types.find(name);
    return it == types.end() ? nullptr : it->second.get();
}

const EnumDecl* Program::findEnum(const std::string& name) const {
    auto it = enums.find(name);
    return it == enums.end() ? nullptr : it->second.get();
}

namespace {

std::string pad(int indent) { return std::string(static_cast<std::size_t>(indent) * 2, ' '); }

void dumpStmt(std::ostringstream& out, const Stmt& stmt, int indent);

void dumpExpr(std::ostringstream& out, const Expr& expr, int indent) {
    out << pad(indent) << exprKindName(expr.kind);
    switch (expr.kind) {
        case ExprKind::Number: out << ' ' << expr.number; break;
        case ExprKind::String: out << " \"" << expr.text << '"'; break;
        case ExprKind::Color: out << ' ' << expr.text; break;
        case ExprKind::Boolean: out << ' ' << (expr.boolean ? "true" : "false"); break;
        case ExprKind::Identifier: out << ' ' << expr.text; break;
        case ExprKind::Unary:
        case ExprKind::Binary: out << " '" << expr.text << '\''; break;
        case ExprKind::Member: out << " ." << expr.text; break;
        case ExprKind::Call:
            out << " generic=<" << expr.genericArgs.size() << "> args=" << expr.args.size();
            break;
        default: break;
    }
    out << '\n';
    for (const auto& child : expr.children) {
        if (child) dumpExpr(out, *child, indent + 1);
    }
    for (const auto& arg : expr.args) {
        if (!arg.name.empty()) out << pad(indent + 1) << "named " << arg.name << '\n';
        if (arg.value) dumpExpr(out, *arg.value, indent + 1);
    }
    if (expr.condition) {
        out << pad(indent + 1) << "condition\n";
        dumpExpr(out, *expr.condition, indent + 2);
    }
    for (const auto& s : expr.thenBody) dumpStmt(out, *s, indent + 1);
    for (const auto& s : expr.elseBody) dumpStmt(out, *s, indent + 1);
    for (const auto& c : expr.cases) {
        out << pad(indent + 1) << "case\n";
        if (c.test) dumpExpr(out, *c.test, indent + 2);
        for (const auto& s : c.body) dumpStmt(out, *s, indent + 2);
    }
    if (expr.from) {
        out << pad(indent + 1) << "from\n";
        dumpExpr(out, *expr.from, indent + 2);
    }
    if (expr.to) {
        out << pad(indent + 1) << "to\n";
        dumpExpr(out, *expr.to, indent + 2);
    }
    if (expr.by) {
        out << pad(indent + 1) << "by\n";
        dumpExpr(out, *expr.by, indent + 2);
    }
    if (expr.iterable) {
        out << pad(indent + 1) << "iterable\n";
        dumpExpr(out, *expr.iterable, indent + 2);
    }
    if (!expr.body.empty()) {
        out << pad(indent + 1) << "body\n";
        for (const auto& s : expr.body) dumpStmt(out, *s, indent + 2);
    }
}

void dumpStmt(std::ostringstream& out, const Stmt& stmt, int indent) {
    out << pad(indent) << stmtKindName(stmt.kind);
    switch (stmt.kind) {
        case StmtKind::Import: out << ' ' << stmt.import.path; break;
        case StmtKind::EnumDecl: out << ' ' << stmt.enumDecl->name; break;
        case StmtKind::TypeDecl: out << ' ' << stmt.typeDecl->name; break;
        case StmtKind::FunctionDecl: out << ' ' << stmt.function->name; break;
        case StmtKind::VarDecl: {
            for (const auto& v : stmt.vars) out << ' ' << v.name;
            break;
        }
        case StmtKind::Assign: out << " '" << stmt.assignOp << '\''; break;
        case StmtKind::TupleAssign: {
            for (const auto& n : stmt.tupleNames) out << ' ' << n;
            break;
        }
        default: break;
    }
    out << '\n';
    if (stmt.target) dumpExpr(out, *stmt.target, indent + 1);
    if (stmt.value) dumpExpr(out, *stmt.value, indent + 1);
    if (stmt.expr) dumpExpr(out, *stmt.expr, indent + 1);
    if (stmt.condition) dumpExpr(out, *stmt.condition, indent + 1);
    for (const auto& v : stmt.vars) {
        if (v.init) dumpExpr(out, *v.init, indent + 1);
    }
    for (const auto& s : stmt.thenBody) dumpStmt(out, *s, indent + 1);
    for (const auto& s : stmt.elseBody) dumpStmt(out, *s, indent + 1);
    for (const auto& s : stmt.body) dumpStmt(out, *s, indent + 1);
    for (const auto& s : stmt.onceBody) dumpStmt(out, *s, indent + 1);
    if (stmt.from) dumpExpr(out, *stmt.from, indent + 1);
    if (stmt.to) dumpExpr(out, *stmt.to, indent + 1);
    if (stmt.by) dumpExpr(out, *stmt.by, indent + 1);
    if (stmt.iterable) dumpExpr(out, *stmt.iterable, indent + 1);
    if (stmt.function) {
        for (const auto& s : stmt.function->body) dumpStmt(out, *s, indent + 1);
    }
}

}  // namespace

std::string dump(const Expr& expr, int indent) {
    std::ostringstream out;
    dumpExpr(out, expr, indent);
    return out.str();
}

std::string dump(const Stmt& stmt, int indent) {
    std::ostringstream out;
    dumpStmt(out, stmt, indent);
    return out.str();
}

std::string dump(const Program& program) {
    std::ostringstream out;
    for (const auto& s : program.statements) dumpStmt(out, *s, 0);
    return out.str();
}

}  // namespace pine
