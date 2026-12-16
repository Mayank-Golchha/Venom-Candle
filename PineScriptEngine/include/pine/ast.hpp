#pragma once

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "pine/diagnostics.hpp"

namespace pine {

struct Expr;
struct Stmt;

using ExprPtr = std::unique_ptr<Expr>;
using StmtPtr = std::unique_ptr<Stmt>;

struct TypeSpec {
    std::string name;               // full dotted name, e.g. "array" or "chart.point"
    std::vector<std::string> path;  // {"chart", "point"}
    std::vector<TypeSpec> typeArgs;
    bool isArray = false;
    std::string qualifier;  // "const", "simple", "series" when explicitly given

    [[nodiscard]] bool empty() const { return name.empty(); }
    [[nodiscard]] std::string toString() const;
};

struct Param {
    std::string name;
    TypeSpec type;
    bool hasType = false;
    std::string qualifier;
    ExprPtr defaultValue;
    SourceLoc loc;
};

struct Arg {
    std::string name;  // empty when positional
    ExprPtr value;
    SourceLoc loc;
};

enum class ExprKind {
    Number,
    String,
    Color,
    Boolean,
    Na,
    Identifier,
    Array,
    Unary,
    Binary,
    Ternary,
    Call,
    Member,
    Index,
    If,
    Switch,
    For,
    While,
};

[[nodiscard]] const char* exprKindName(ExprKind kind);

struct SwitchCaseAst {
    ExprPtr test;  // null means default case
    std::vector<StmtPtr> body;
    bool inlineBody = false;
    SourceLoc loc;
};

struct Expr {
    ExprKind kind = ExprKind::Na;
    SourceLoc loc;
    std::string text;
    double number = 0.0;
    bool boolean = false;

    // Unary/Binary/Ternary/Index/Call/Member child expressions.
    // Call: children[0] is the callee.
    // Member: children[0] is the object; text is the member name.
    // Index: children[0] is the base, children[1] is the index.
    std::vector<ExprPtr> children;

    std::vector<Arg> args;
    std::vector<TypeSpec> genericArgs;

    // if expression
    ExprPtr condition;
    std::vector<StmtPtr> thenBody;
    std::vector<StmtPtr> elseBody;
    bool hasElse = false;

    // switch expression
    ExprPtr subject;
    std::vector<SwitchCaseAst> cases;

    // for / while expression
    std::string loopVar;
    std::vector<std::string> loopVars;
    bool isForIn = false;
    bool isTupleLoop = false;
    ExprPtr from;
    ExprPtr to;
    ExprPtr by;
    ExprPtr iterable;
    std::vector<StmtPtr> body;

    [[nodiscard]] bool isLiteral() const {
        return kind == ExprKind::Number || kind == ExprKind::String || kind == ExprKind::Color ||
               kind == ExprKind::Boolean || kind == ExprKind::Na;
    }
};

struct EnumMemberAst {
    std::string name;
    std::string value;
    bool hasValue = false;
    SourceLoc loc;
};

struct EnumDecl {
    std::string name;
    std::vector<EnumMemberAst> members;
    bool isExport = false;
    SourceLoc loc;
};

struct TypeFieldAst {
    std::string name;
    TypeSpec type;
    bool hasType = false;
    bool varip = false;
    ExprPtr defaultValue;
    SourceLoc loc;
};

struct TypeDecl {
    std::string name;
    std::vector<TypeFieldAst> fields;
    bool isExport = false;
    SourceLoc loc;
};

struct FunctionDecl {
    std::string name;
    TypeSpec returnType;
    bool hasReturnType = false;
    std::string returnQualifier;
    bool isMethod = false;
    bool isExport = false;
    std::vector<Param> params;
    std::vector<StmtPtr> body;
    bool inlineBody = false;
    SourceLoc loc;
};

struct VarDeclItem {
    std::string name;
    TypeSpec type;
    bool hasType = false;
    std::string qualifier;
    bool isVar = false;
    bool isVarip = false;
    ExprPtr init;
    SourceLoc loc;
};

struct ImportDecl {
    std::string path;
    std::string alias;
    SourceLoc loc;
};

enum class StmtKind {
    Import,
    EnumDecl,
    TypeDecl,
    FunctionDecl,
    VarDecl,
    Assign,
    ExprStmt,
    If,
    For,
    While,
    Break,
    Continue,
    Once,
    TupleAssign,
    Block,
};

[[nodiscard]] const char* stmtKindName(StmtKind kind);

struct Stmt {
    StmtKind kind = StmtKind::ExprStmt;
    SourceLoc loc;

    ImportDecl import;
    std::shared_ptr<EnumDecl> enumDecl;
    std::shared_ptr<TypeDecl> typeDecl;
    std::shared_ptr<FunctionDecl> function;

    std::vector<VarDeclItem> vars;

    // Assignment / expression statement
    ExprPtr target;
    ExprPtr value;
    std::string assignOp;
    ExprPtr expr;

    // if / while / once
    ExprPtr condition;
    std::vector<StmtPtr> thenBody;
    std::vector<StmtPtr> elseBody;
    bool hasElse = false;

    // for
    std::string loopVar;
    std::vector<std::string> loopVars;
    bool isForIn = false;
    bool isTupleLoop = false;
    ExprPtr from;
    ExprPtr to;
    ExprPtr by;
    ExprPtr iterable;
    std::vector<StmtPtr> body;

    // once
    std::vector<StmtPtr> onceBody;

    // tuple destructuring
    std::vector<std::string> tupleNames;
};

struct Program {
    std::vector<StmtPtr> statements;
    std::unordered_map<std::string, std::shared_ptr<FunctionDecl>> functions;
    std::unordered_map<std::string, std::shared_ptr<TypeDecl>> types;
    std::unordered_map<std::string, std::shared_ptr<EnumDecl>> enums;
    int version = 0;
    std::string filename;

    [[nodiscard]] const FunctionDecl* findFunction(const std::string& name) const;
    [[nodiscard]] const TypeDecl* findType(const std::string& name) const;
    [[nodiscard]] const EnumDecl* findEnum(const std::string& name) const;
};

// Debug helpers used by the parser tests.
[[nodiscard]] std::string dump(const Expr& expr, int indent = 0);
[[nodiscard]] std::string dump(const Stmt& stmt, int indent = 0);
[[nodiscard]] std::string dump(const Program& program);

}  // namespace pine
