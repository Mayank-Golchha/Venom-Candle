#include "pine/typecheck.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace pine {
namespace {

Type makeType(TypeKind kind, Qualifier qualifier = Qualifier::Series) {
    Type type;
    type.kind = kind;
    type.qualifier = qualifier;
    return type;
}

Type makeUnknown(Qualifier qualifier = Qualifier::Series) {
    return makeType(TypeKind::Unknown, qualifier);
}

Type makeNamed(TypeKind kind, std::string name, Qualifier qualifier = Qualifier::Series) {
    Type type = makeType(kind, qualifier);
    type.name = std::move(name);
    return type;
}

Type makeArray(Type element, Qualifier qualifier = Qualifier::Series) {
    Type type = makeType(TypeKind::Array, qualifier);
    type.first = std::make_shared<Type>(std::move(element));
    return type;
}

Type makeMap(Type key, Type value, Qualifier qualifier = Qualifier::Series) {
    Type type = makeType(TypeKind::Map, qualifier);
    type.first = std::make_shared<Type>(std::move(key));
    type.second = std::make_shared<Type>(std::move(value));
    return type;
}

Type makeTuple(std::vector<Type> items, Qualifier qualifier = Qualifier::Series) {
    Type type = makeType(TypeKind::Tuple, qualifier);
    type.tuple = std::move(items);
    return type;
}

bool isUnknown(const Type& type) { return type.kind == TypeKind::Unknown; }
bool isNa(const Type& type) { return type.kind == TypeKind::Na; }
bool isNumeric(const Type& type) {
    return type.kind == TypeKind::Int || type.kind == TypeKind::Float;
}
bool isStringLike(const Type& type) {
    return type.kind == TypeKind::String || type.kind == TypeKind::Color ||
           type.kind == TypeKind::Enum;
}

Qualifier qualifierFromText(const std::string& text, Qualifier fallback) {
    if (text == "const") return Qualifier::Const;
    if (text == "simple") return Qualifier::Simple;
    if (text == "series") return Qualifier::Series;
    return fallback;
}

Qualifier maxQualifier(Qualifier a, Qualifier b) {
    return static_cast<int>(a) >= static_cast<int>(b) ? a : b;
}

Type unify(const Type& a, const Type& b) {
    if (isUnknown(a)) return b;
    if (isUnknown(b)) return a;
    if (isNa(a)) return b;
    if (isNa(b)) return a;
    if (isNumeric(a) && isNumeric(b)) {
        TypeKind kind = (a.kind == TypeKind::Int && b.kind == TypeKind::Int) ? TypeKind::Int
                                                                           : TypeKind::Float;
        return makeType(kind, maxQualifier(a.qualifier, b.qualifier));
    }
    if (a.kind == b.kind) {
        Type out = a;
        out.qualifier = maxQualifier(a.qualifier, b.qualifier);
        if (a.kind == TypeKind::Array || a.kind == TypeKind::Map) {
            out.first = std::make_shared<Type>(unify(*a.first, *b.first));
            if (a.kind == TypeKind::Map) {
                out.second = std::make_shared<Type>(unify(*a.second, *b.second));
            }
        } else if (a.kind == TypeKind::Tuple) {
            if (a.tuple.size() == b.tuple.size()) {
                out.tuple.clear();
                for (std::size_t i = 0; i < a.tuple.size(); ++i) {
                    out.tuple.push_back(unify(a.tuple[i], b.tuple[i]));
                }
            } else {
                return makeUnknown(maxQualifier(a.qualifier, b.qualifier));
            }
        } else if (a.kind == TypeKind::Object || a.kind == TypeKind::Enum) {
            if (a.name != b.name) {
                return makeUnknown(maxQualifier(a.qualifier, b.qualifier));
            }
        }
        return out;
    }
    if (isStringLike(a) && isStringLike(b)) {
        return makeType(TypeKind::String, maxQualifier(a.qualifier, b.qualifier));
    }
    return makeUnknown(maxQualifier(a.qualifier, b.qualifier));
}

bool isDrawKind(std::string_view name) {
    return name == "label" || name == "line" || name == "box" || name == "table" ||
           name == "linefill";
}

bool isNamespaceName(std::string_view name) {
    static const std::unordered_set<std::string> names = {
        "ta",     "math",   "array",  "map",     "str",    "color", "plot",   "input",
        "barstate", "syminfo", "timeframe", "strategy", "request", "runtime", "chart",
        "label",  "line",   "box",    "table",   "linefill", "alert", "session", "time",
        "shape",  "location", "size", "barmerge", "xloc",  "yloc", "text",  "extend",
    };
    return names.count(std::string(name)) != 0;
}

std::string pathOf(const Expr& expr) {
    if (expr.kind == ExprKind::Identifier) return expr.text;
    if (expr.kind == ExprKind::Member && !expr.children.empty()) {
        std::string base = pathOf(*expr.children[0]);
        if (base.empty()) return {};
        return base + "." + expr.text;
    }
    return {};
}

}  // namespace

std::string typeToString(const Type& type) {
    std::string out;
    if (type.qualifier != Qualifier::Series) {
        out = type.qualifier == Qualifier::Const ? "const " : "simple ";
    }
    switch (type.kind) {
        case TypeKind::Unknown: out += "unknown"; break;
        case TypeKind::Void: out += "void"; break;
        case TypeKind::Na: out += "na"; break;
        case TypeKind::Int: out += "int"; break;
        case TypeKind::Float: out += "float"; break;
        case TypeKind::Bool: out += "bool"; break;
        case TypeKind::String: out += "string"; break;
        case TypeKind::Color: out += "color"; break;
        case TypeKind::Object: out += type.name.empty() ? "object" : type.name; break;
        case TypeKind::Enum: out += type.name.empty() ? "enum" : type.name; break;
        case TypeKind::Array:
            out += "array<" + (type.first ? typeToString(*type.first) : "unknown") + ">";
            break;
        case TypeKind::Map:
            out += "map<" + (type.first ? typeToString(*type.first) : "unknown") + ", " +
                   (type.second ? typeToString(*type.second) : "unknown") + ">";
            break;
        case TypeKind::Tuple: {
            out += "[";
            for (std::size_t i = 0; i < type.tuple.size(); ++i) {
                if (i) out += ", ";
                out += typeToString(type.tuple[i]);
            }
            out += "]";
            break;
        }
    }
    return out;
}

namespace {

class Checker {
public:
    Checker(Program& program, DiagnosticBag& diagnostics, TypeCheckOptions options)
        : program_(program), diagnostics_(diagnostics), options_(options) {}

    void run() {
        scopes_.emplace_back();
        registerDeclarations();

        for (const auto& stmt : program_.statements) {
            if (!stmt) continue;
            if (stmt->kind == StmtKind::TypeDecl && stmt->typeDecl) {
                checkTypeFields(*stmt->typeDecl);
            } else if (stmt->kind == StmtKind::EnumDecl && stmt->enumDecl) {
                checkEnum(*stmt->enumDecl);
            }
        }

        for (const auto& stmt : program_.statements) {
            if (!stmt) continue;
            (void)checkStmt(*stmt);
        }
    }

private:
    struct Variable {
        Type type;
        bool explicitQualifier = false;
        bool isConst = false;
        bool isVar = false;
        SourceLoc loc;
    };

    struct FieldInfo {
        Type type;
        SourceLoc loc;
    };

    using Scope = std::unordered_map<std::string, std::shared_ptr<Variable>>;

    void registerDeclarations() {
        for (const auto& [name, decl] : program_.types) {
            (void)name;
            if (!decl) continue;
            typeDecls_[decl->name] = decl.get();
            auto& fields = typeFields_[decl->name];
            for (const auto& field : decl->fields) {
                Type type = field.hasType ? typeFromSpec(field.type) : makeUnknown();
                if (!field.hasType && field.defaultValue) {
                    type = checkExpr(*field.defaultValue);
                }
                fields[field.name] = FieldInfo{type, field.loc};
            }
        }
        for (const auto& [name, decl] : program_.enums) {
            (void)name;
            if (decl) enumDecls_[decl->name] = decl.get();
        }
        for (const auto& [name, decl] : program_.functions) {
            (void)name;
            if (!decl) continue;
            functionDecls_[decl->name] = decl.get();
            Type declared = decl->hasReturnType ? typeFromSpec(decl->returnType)
                                                : makeUnknown();
            if (decl->hasReturnType && !decl->returnQualifier.empty()) {
                declared.qualifier = qualifierFromText(decl->returnQualifier, declared.qualifier);
            }
            functionReturns_[decl.get()] = declared;
        }
    }

    void checkTypeFields(const TypeDecl& decl) {
        auto& fields = typeFields_[decl.name];
        for (const auto& field : decl.fields) {
            Type fieldType = field.hasType ? typeFromSpec(field.type) : makeUnknown();
            if (!field.hasType && field.defaultValue) {
                fieldType = checkExpr(*field.defaultValue);
            }
            fields[field.name] = FieldInfo{fieldType, field.loc};
            if (field.defaultValue) {
                Type value = checkExpr(*field.defaultValue);
                if (field.hasType || !isUnknown(fieldType)) {
                    checkAssignable(fieldType, value, hasExplicitQualifier(field.type),
                                    field.loc,
                                    "default value for field '" + field.name + "'");
                }
            }
        }
    }

    void checkEnum(const EnumDecl& decl) {
        (void)decl;
    }

    void report(SourceLoc loc, std::string message) {
        diagnostics_.error(std::move(message), loc, program_.filename);
    }

    void reportAssign(SourceLoc loc, const std::string& what, const Type& target,
                      const Type& value) {
        report(loc, "cannot assign " + typeToString(value) + " to " + what + " of type " +
                        typeToString(target));
    }

    static bool hasExplicitQualifier(const TypeSpec& spec) {
        return !spec.qualifier.empty();
    }

    Type typeFromSpec(const TypeSpec& spec) {
        Type type;
        const std::string& name = spec.name;
        if (name == "int") type = makeType(TypeKind::Int);
        else if (name == "float") type = makeType(TypeKind::Float);
        else if (name == "bool") type = makeType(TypeKind::Bool);
        else if (name == "string") type = makeType(TypeKind::String);
        else if (name == "color") type = makeType(TypeKind::Color);
        else if (name == "na") type = makeType(TypeKind::Na);
        else if (name == "void") type = makeType(TypeKind::Void);
        else if (name == "array") {
            Type element = spec.typeArgs.empty() ? makeUnknown() : typeFromSpec(spec.typeArgs[0]);
            type = makeArray(std::move(element));
        } else if (name == "map") {
            Type key = spec.typeArgs.size() > 0 ? typeFromSpec(spec.typeArgs[0]) : makeUnknown();
            Type value = spec.typeArgs.size() > 1 ? typeFromSpec(spec.typeArgs[1]) : makeUnknown();
            type = makeMap(std::move(key), std::move(value));
        } else if (name == "matrix") {
            type = makeUnknown();
        } else if (typeDecls_.count(name)) {
            type = makeNamed(TypeKind::Object, name);
        } else if (enumDecls_.count(name)) {
            type = makeNamed(TypeKind::Enum, name);
        } else if (isDrawKind(name)) {
            type = makeNamed(TypeKind::Object, name);
        } else {
            type = makeUnknown();
        }
        if (spec.isArray) type = makeArray(std::move(type));
        type.qualifier = qualifierFromText(spec.qualifier, Qualifier::Series);
        return type;
    }

    Type paramType(const Param& param) {
        Type type = param.hasType ? typeFromSpec(param.type) : makeUnknown();
        if (!param.qualifier.empty()) type.qualifier = qualifierFromText(param.qualifier,
                                                                         type.qualifier);
        return type;
    }

    Type returnTypeOf(const FunctionDecl& decl) {
        auto it = functionReturns_.find(&decl);
        if (it != functionReturns_.end() && !isUnknown(it->second)) return it->second;
        if (decl.hasReturnType) return typeFromSpec(decl.returnType);
        return makeUnknown();
    }

    std::shared_ptr<Variable> findVar(const std::string& name) const {
        for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it) {
            auto found = it->find(name);
            if (found != it->end()) return found->second;
        }
        return nullptr;
    }

    std::shared_ptr<Variable> declare(const std::string& name, Type type,
                                      bool explicitQualifier, bool isVar, SourceLoc loc) {
        auto var = std::make_shared<Variable>();
        var->type = std::move(type);
        var->explicitQualifier = explicitQualifier;
        var->isConst = explicitQualifier && var->type.qualifier == Qualifier::Const;
        var->isVar = isVar;
        var->loc = loc;
        if (scopes_.empty()) scopes_.emplace_back();
        scopes_.back()[name] = var;
        return var;
    }

    void pushScope() { scopes_.emplace_back(); }
    void popScope() {
        if (scopes_.size() > 1) scopes_.pop_back();
    }

    bool checkAssignable(const Type& target, const Type& value, bool enforceQualifier,
                         SourceLoc loc, const std::string& what) {
        if (isUnknown(target) || isUnknown(value)) return true;
        if (isNa(value)) return true;
        if (target.kind == TypeKind::Na) {
            if (isNa(value)) return true;
            reportAssign(loc, what, target, value);
            return false;
        }
        if (value.kind == TypeKind::Void) {
            report(loc, what + " cannot use a void expression");
            return false;
        }
        if (enforceQualifier && static_cast<int>(value.qualifier) >
                                    static_cast<int>(target.qualifier)) {
            report(loc, what + " expects " + typeToString(target) + " but got " +
                            typeToString(value) + " (series value used where a " +
                            (target.qualifier == Qualifier::Const ? "const" : "simple") +
                            " value is required)");
            return false;
        }

        bool compatible = false;
        switch (target.kind) {
            case TypeKind::Int:
                compatible = isNumeric(value);
                break;
            case TypeKind::Float:
                compatible = value.kind == TypeKind::Float || value.kind == TypeKind::Int;
                break;
            case TypeKind::Bool: compatible = value.kind == TypeKind::Bool; break;
            case TypeKind::String:
                compatible = value.kind == TypeKind::String || value.kind == TypeKind::Enum;
                break;
            case TypeKind::Color:
                compatible = value.kind == TypeKind::Color || value.kind == TypeKind::String;
                break;
            case TypeKind::Object:
                compatible = value.kind == TypeKind::Object &&
                             (value.name == target.name || target.name.empty() ||
                              value.name.empty());
                break;
            case TypeKind::Enum:
                compatible = value.kind == TypeKind::Enum &&
                             (value.name == target.name || target.name.empty() ||
                              value.name.empty());
                break;
            case TypeKind::Array:
                if (value.kind != TypeKind::Array) break;
                if (!target.first || !value.first) {
                    compatible = true;
                } else {
                    compatible = checkAssignableSilent(*target.first, *value.first);
                }
                break;
            case TypeKind::Map:
                if (value.kind != TypeKind::Map) break;
                if (!target.first || !target.second || !value.first || !value.second) {
                    compatible = true;
                } else {
                    compatible = checkAssignableSilent(*target.first, *value.first) &&
                                 checkAssignableSilent(*target.second, *value.second);
                }
                break;
            case TypeKind::Tuple:
                if (value.kind != TypeKind::Tuple || value.tuple.size() != target.tuple.size()) {
                    break;
                }
                compatible = true;
                for (std::size_t i = 0; i < target.tuple.size(); ++i) {
                    if (!checkAssignableSilent(target.tuple[i], value.tuple[i])) {
                        compatible = false;
                        break;
                    }
                }
                break;
            case TypeKind::Unknown:
            case TypeKind::Void:
            case TypeKind::Na: compatible = true; break;
        }

        if (!compatible) {
            reportAssign(loc, what, target, value);
            return false;
        }
        return true;
    }

    bool checkAssignableSilent(const Type& target, const Type& value) {
        if (isUnknown(target) || isUnknown(value) || isNa(value)) return true;
        switch (target.kind) {
            case TypeKind::Int: return isNumeric(value);
            case TypeKind::Float: return isNumeric(value);
            case TypeKind::Bool: return value.kind == TypeKind::Bool;
            case TypeKind::String: return isStringLike(value);
            case TypeKind::Color:
                return value.kind == TypeKind::Color || value.kind == TypeKind::String;
            case TypeKind::Object:
                return value.kind == TypeKind::Object &&
                       (value.name == target.name || target.name.empty() || value.name.empty());
            case TypeKind::Enum:
                return value.kind == TypeKind::Enum &&
                       (value.name == target.name || target.name.empty() || value.name.empty());
            case TypeKind::Array:
                return value.kind == TypeKind::Array && target.first && value.first
                           ? checkAssignableSilent(*target.first, *value.first)
                           : value.kind == TypeKind::Array;
            case TypeKind::Map:
                return value.kind == TypeKind::Map;
            case TypeKind::Tuple:
                if (value.kind != TypeKind::Tuple || value.tuple.size() != target.tuple.size()) {
                    return false;
                }
                for (std::size_t i = 0; i < target.tuple.size(); ++i) {
                    if (!checkAssignableSilent(target.tuple[i], value.tuple[i])) return false;
                }
                return true;
            case TypeKind::Na: return isNa(value);
            default: return true;
        }
    }

    // ---- expressions ---------------------------------------------------

    Type checkExpr(const Expr& expr) {
        switch (expr.kind) {
            case ExprKind::Number: {
                if (std::floor(expr.number) == expr.number && std::fabs(expr.number) < 9.0e15) {
                    return makeType(TypeKind::Int, Qualifier::Const);
                }
                return makeType(TypeKind::Float, Qualifier::Const);
            }
            case ExprKind::String: return makeType(TypeKind::String, Qualifier::Const);
            case ExprKind::Color: return makeType(TypeKind::Color, Qualifier::Const);
            case ExprKind::Boolean: return makeType(TypeKind::Bool, Qualifier::Const);
            case ExprKind::Na: return makeType(TypeKind::Na, Qualifier::Const);
            case ExprKind::Identifier: return checkIdentifier(expr);
            case ExprKind::Array: {
                Type element = makeUnknown(Qualifier::Const);
                for (const auto& child : expr.children) {
                    element = unify(element, checkExpr(*child));
                }
                return makeArray(std::move(element), Qualifier::Const);
            }
            case ExprKind::Unary: return checkUnary(expr);
            case ExprKind::Binary: return checkBinary(expr);
            case ExprKind::Ternary: {
                if (expr.children.size() < 3) return makeUnknown();
                Type cond = checkExpr(*expr.children[0]);
                checkCondition(cond, expr.children[0]->loc, "ternary condition");
                Type a = checkExpr(*expr.children[1]);
                Type b = checkExpr(*expr.children[2]);
                return unify(a, b);
            }
            case ExprKind::Call: return checkCall(expr);
            case ExprKind::Member: return checkMember(expr);
            case ExprKind::Index: return checkIndex(expr);
            case ExprKind::If: {
                if (expr.condition) {
                    checkCondition(checkExpr(*expr.condition), expr.condition->loc, "if condition");
                }
                Type thenType = checkStatements(expr.thenBody);
                Type elseType = expr.hasElse ? checkStatements(expr.elseBody)
                                             : makeType(TypeKind::Na, Qualifier::Const);
                return unify(thenType, elseType);
            }
            case ExprKind::Switch: return checkSwitchExpr(expr);
            case ExprKind::For: {
                pushScope();
                checkForBinding(expr.loopVar, expr.loopVars, expr.isForIn, expr.isTupleLoop,
                                expr.from.get(), expr.to.get(), expr.by.get(),
                                expr.iterable.get(), expr.loc);
                Type body = checkStatements(expr.body);
                popScope();
                return body;
            }
            case ExprKind::While: {
                if (expr.condition) {
                    checkCondition(checkExpr(*expr.condition), expr.condition->loc,
                                   "while condition");
                }
                return checkStatements(expr.body);
            }
        }
        return makeUnknown();
    }

    void checkCondition(const Type& type, SourceLoc loc, const std::string& what) {
        if (isUnknown(type) || isNa(type)) return;
        if (type.kind != TypeKind::Bool) {
            report(loc, what + " must be bool, got " + typeToString(type));
        }
    }

    Type checkIdentifier(const Expr& expr) {
        const std::string& name = expr.text;
        if (name == "na") return makeType(TypeKind::Na, Qualifier::Const);
        if (auto var = findVar(name)) return var->type;

        static const std::unordered_set<std::string> floatSeries = {
            "open", "high", "low", "close", "volume", "hl2", "hlc3", "ohlc4",
            "buy_volume", "sell_volume", "delta", "delta_percent",
        };
        if (floatSeries.count(name)) return makeType(TypeKind::Float);
        if (name == "bar_index" || name == "last_bar_index" || name == "time" ||
            name == "timenow") {
            return makeType(TypeKind::Int, name == "timenow" ? Qualifier::Simple
                                                             : Qualifier::Series);
        }
        static const std::unordered_set<std::string> timeParts = {
            "year", "month", "dayofmonth", "hour", "minute", "second", "dayofweek",
        };
        if (timeParts.count(name)) return makeType(TypeKind::Int);

        if (isNamespaceName(name) || functionDecls_.count(name) || typeDecls_.count(name) ||
            enumDecls_.count(name)) {
            return makeUnknown();
        }
        if (options_.strictIdentifiers) {
            report(expr.loc, "undefined identifier '" + name + "'");
        }
        return makeUnknown();
    }

    Type checkUnary(const Expr& expr) {
        if (expr.children.empty()) return makeUnknown();
        Type operand = checkExpr(*expr.children[0]);
        if (expr.text == "not") {
            if (!isUnknown(operand) && !isNa(operand) && operand.kind != TypeKind::Bool) {
                report(expr.loc, "operator 'not' expects bool, got " + typeToString(operand));
            }
            return makeType(TypeKind::Bool, operand.qualifier);
        }
        if (expr.text == "-" || expr.text == "+") {
            if (!isUnknown(operand) && !isNa(operand) && !isNumeric(operand)) {
                report(expr.loc, "unary '" + expr.text + "' expects a number, got " +
                                     typeToString(operand));
                return makeUnknown(operand.qualifier);
            }
            return operand;
        }
        return operand;
    }

    Type checkBinary(const Expr& expr) {
        if (expr.children.size() < 2) return makeUnknown();
        Type a = checkExpr(*expr.children[0]);
        Type b = checkExpr(*expr.children[1]);
        const std::string& op = expr.text;
        Qualifier qualifier = maxQualifier(a.qualifier, b.qualifier);

        if (op == "and" || op == "&&" || op == "or" || op == "||") {
            checkCondition(a, expr.children[0]->loc, "left operand of '" + op + "'");
            checkCondition(b, expr.children[1]->loc, "right operand of '" + op + "'");
            return makeType(TypeKind::Bool, qualifier);
        }
        if (op == "==" || op == "!=") return makeType(TypeKind::Bool, qualifier);
        if (op == "<" || op == ">" || op == "<=" || op == ">=") {
            bool okay = isUnknown(a) || isUnknown(b) || isNa(a) || isNa(b) ||
                        (isNumeric(a) && isNumeric(b)) || (isStringLike(a) && isStringLike(b));
            if (!okay) {
                report(expr.loc, "operator '" + op + "' cannot compare " + typeToString(a) +
                                     " with " + typeToString(b));
            }
            return makeType(TypeKind::Bool, qualifier);
        }
        if (op == "+") {
            if (isUnknown(a) || isUnknown(b)) return makeUnknown(qualifier);
            if (isNa(a)) return b;
            if (isNa(b)) return a;
            if (a.kind == TypeKind::String || b.kind == TypeKind::String ||
                a.kind == TypeKind::Color || b.kind == TypeKind::Color) {
                return makeType(TypeKind::String, qualifier);
            }
            if (isNumeric(a) && isNumeric(b)) {
                TypeKind kind = (a.kind == TypeKind::Int && b.kind == TypeKind::Int)
                                    ? TypeKind::Int
                                    : TypeKind::Float;
                return makeType(kind, qualifier);
            }
            report(expr.loc, "operator '+' cannot be applied to " + typeToString(a) + " and " +
                                 typeToString(b));
            return makeUnknown(qualifier);
        }
        if (op == "-" || op == "*" || op == "/" || op == "%") {
            if (isUnknown(a) || isUnknown(b)) return makeUnknown(qualifier);
            if (isNa(a) || isNa(b)) return makeType(TypeKind::Float, qualifier);
            if (!isNumeric(a) || !isNumeric(b)) {
                report(expr.loc, "operator '" + op + "' expects numbers, got " +
                                     typeToString(a) + " and " + typeToString(b));
                return makeUnknown(qualifier);
            }
            TypeKind kind = TypeKind::Float;
            if (op != "/" && a.kind == TypeKind::Int && b.kind == TypeKind::Int) {
                kind = TypeKind::Int;
            }
            return makeType(kind, qualifier);
        }
        return makeUnknown(qualifier);
    }

    Type checkIndex(const Expr& expr) {
        if (expr.children.size() < 2) return makeUnknown();
        Type base = checkExpr(*expr.children[0]);
        Type index = checkExpr(*expr.children[1]);
        if (!isUnknown(index) && !isNa(index) && index.kind != TypeKind::Int &&
            index.kind != TypeKind::Float) {
            report(expr.children[1]->loc, "index must be an int, got " + typeToString(index));
        }
        if (isUnknown(base)) return makeUnknown(base.qualifier);
        if (base.kind == TypeKind::Array) {
            return base.first ? *base.first : makeUnknown();
        }
        if (base.kind == TypeKind::Map) {
            return base.second ? *base.second : makeUnknown();
        }
        if (base.kind == TypeKind::String) return makeType(TypeKind::String, base.qualifier);
        if (isNumeric(base)) return base;
        return makeUnknown(base.qualifier);
    }

    Type checkMember(const Expr& expr) {
        if (expr.children.empty()) return makeUnknown();
        const Expr& object = *expr.children[0];
        const std::string& member = expr.text;

        if (object.kind == ExprKind::Identifier) {
            const std::string& base = object.text;
            if (const EnumDecl* decl = findEnum(base)) {
                bool found = false;
                for (const auto& item : decl->members) {
                    if (item.name == member) found = true;
                }
                if (!found) {
                    report(expr.loc, "enum '" + base + "' has no member '" + member + "'");
                }
                return makeNamed(TypeKind::Enum, base, Qualifier::Const);
            }
            if (isDrawKind(base) && member == "all") {
                return makeArray(makeNamed(TypeKind::Object, base, Qualifier::Const),
                                 Qualifier::Const);
            }
            Type constant;
            if (builtinConstantType(base + "." + member, constant)) return constant;
        }

        Type base = checkExpr(object);
        if (isUnknown(base)) return makeUnknown(base.qualifier);
        if (base.kind == TypeKind::Object) {
            auto typeIt = typeFields_.find(base.name);
            if (typeIt != typeFields_.end()) {
                auto fieldIt = typeIt->second.find(member);
                if (fieldIt != typeIt->second.end()) return fieldIt->second.type;
            }
            if (isDrawKind(base.name)) return makeUnknown();
            report(expr.loc, "type '" + base.name + "' has no field '" + member + "'");
            return makeUnknown();
        }
        if (base.kind == TypeKind::Array || base.kind == TypeKind::Map) {
            if (member == "size") return makeType(TypeKind::Int, base.qualifier);
        }
        return makeUnknown(base.qualifier);
    }

    Type checkSwitchExpr(const Expr& expr) {
        Type subject = expr.subject ? checkExpr(*expr.subject) : makeType(TypeKind::Bool);
        Type result = makeType(TypeKind::Na, Qualifier::Const);
        bool sawDefault = false;
        for (const auto& branch : expr.cases) {
            if (branch.test) {
                Type test = checkExpr(*branch.test);
                if (expr.subject) {
                    bool okay = isUnknown(subject) || isUnknown(test) || isNa(test) ||
                                (isNumeric(subject) && isNumeric(test)) ||
                                (isStringLike(subject) && isStringLike(test));
                    if (!okay) {
                        report(branch.test->loc, "switch case of type " + typeToString(test) +
                                                     " cannot match subject of type " +
                                                     typeToString(subject));
                    }
                } else {
                    checkCondition(test, branch.test->loc, "switch case");
                }
            } else {
                sawDefault = true;
            }
            Type body = checkStatements(branch.body);
            result = unify(result, body);
        }
        (void)sawDefault;
        return result;
    }

    const EnumDecl* findEnum(const std::string& name) const {
        auto it = enumDecls_.find(name);
        return it == enumDecls_.end() ? nullptr : it->second;
    }

    const TypeDecl* findType(const std::string& name) const {
        auto it = typeDecls_.find(name);
        return it == typeDecls_.end() ? nullptr : it->second;
    }

    // ---- calls ---------------------------------------------------------

    Type checkCall(const Expr& expr) {
        if (expr.children.empty()) return makeUnknown();
        const Expr& callee = *expr.children[0];
        std::string path = pathOf(callee);

        std::vector<Type> argTypes;
        std::vector<std::string> argNames;
        argTypes.reserve(expr.args.size());
        argNames.reserve(expr.args.size());
        for (const auto& arg : expr.args) {
            argTypes.push_back(arg.value ? checkExpr(*arg.value) : makeUnknown());
            argNames.push_back(arg.name);
        }

        // UDT constructor.
        if (callee.kind == ExprKind::Member && callee.text == "new" &&
            !callee.children.empty() && callee.children[0]->kind == ExprKind::Identifier) {
            const std::string& typeName = callee.children[0]->text;
            if (const TypeDecl* decl = findType(typeName)) {
                checkConstructor(*decl, argTypes, argNames, expr.loc);
                return makeNamed(TypeKind::Object, typeName);
            }
        }

        if (const FunctionDecl* fn = findFunction(path)) {
            return checkUserCall(*fn, callee.kind == ExprKind::Member &&
                                           path.find('.') != std::string::npos
                                       ? checkExpr(*callee.children[0])
                                       : Type{},
                                 callee.kind == ExprKind::Member, argTypes, argNames,
                                 expr.loc);
        }

        if (path == "time") {
            report(expr.loc, "'time' is a series value, not a function; use time directly");
            return makeUnknown();
        }

        if (callee.kind == ExprKind::Member) {
            Type receiver = checkExpr(*callee.children[0]);
            const std::string& method = callee.text;
            if (const FunctionDecl* fn = findFunction(method)) {
                return checkUserCall(*fn, receiver, true, argTypes, argNames, expr.loc);
            }
            auto methodCall = [&](const std::string& ns) {
                std::vector<Type> withReceiver;
                withReceiver.reserve(argTypes.size() + 1);
                withReceiver.push_back(receiver);
                withReceiver.insert(withReceiver.end(), argTypes.begin(), argTypes.end());
                std::vector<std::string> namesWithReceiver;
                namesWithReceiver.reserve(argNames.size() + 1);
                namesWithReceiver.emplace_back();
                namesWithReceiver.insert(namesWithReceiver.end(), argNames.begin(),
                                          argNames.end());
                return checkBuiltinCall(ns + "." + method, withReceiver, namesWithReceiver,
                                        expr.genericArgs, expr.loc);
            };
            if (receiver.kind == TypeKind::Array) return methodCall("array");
            if (receiver.kind == TypeKind::Map) return methodCall("map");
            if (receiver.kind == TypeKind::String) return methodCall("str");
            std::string namespaceName;
            if (receiver.kind == TypeKind::Object && isDrawKind(receiver.name)) {
                namespaceName = receiver.name;
            }
            if (!namespaceName.empty()) {
                return checkBuiltinCall(namespaceName + "." + method, argTypes, argNames,
                                        expr.genericArgs, expr.loc);
            }
        }

        if (!path.empty()) {
            Type result = checkBuiltinCall(path, argTypes, argNames, expr.genericArgs, expr.loc);
            if (!isUnknown(result) || isBuiltinPath(path)) return result;
        }
        return makeUnknown();
    }

    const FunctionDecl* findFunction(const std::string& name) const {
        auto it = functionDecls_.find(name);
        return it == functionDecls_.end() ? nullptr : it->second;
    }

    Type checkUserCall(const FunctionDecl& fn, const Type& receiver, bool hasReceiver,
                       const std::vector<Type>& argTypes,
                       const std::vector<std::string>& argNames, SourceLoc loc) {
        std::vector<Type> bound(fn.params.size());
        std::vector<bool> provided(fn.params.size(), false);

        std::size_t positionalIndex = 0;
        for (std::size_t i = 0; i < argTypes.size(); ++i) {
            std::size_t target = fn.params.size();
            if (!argNames[i].empty()) {
                for (std::size_t p = 0; p < fn.params.size(); ++p) {
                    if (fn.params[p].name == argNames[i]) {
                        target = p;
                        break;
                    }
                }
                if (target == fn.params.size()) {
                    report(loc, "unknown named argument '" + argNames[i] + "' in call to '" +
                                    fn.name + "'");
                    continue;
                }
            } else {
                while (positionalIndex < fn.params.size() && provided[positionalIndex]) {
                    ++positionalIndex;
                }
                if (positionalIndex >= fn.params.size()) {
                    report(loc, "too many arguments in call to '" + fn.name + "'");
                    continue;
                }
                target = positionalIndex++;
            }
            provided[target] = true;
            bound[target] = argTypes[i];
        }

        if (hasReceiver && fn.isMethod && !fn.params.empty() && !provided[0]) {
            bound[0] = receiver;
            provided[0] = true;
        }

        for (std::size_t p = 0; p < fn.params.size(); ++p) {
            const Param& param = fn.params[p];
            Type expected = paramType(param);
            if (provided[p]) {
                bool enforce = hasExplicitQualifier(param.type) || !param.qualifier.empty();
                checkAssignable(expected, bound[p], enforce, loc,
                                "argument '" + param.name + "' of '" + fn.name + "'");
            } else if (param.defaultValue) {
                Type fallback = checkExpr(*param.defaultValue);
                checkAssignable(expected, fallback,
                                hasExplicitQualifier(param.type) || !param.qualifier.empty(),
                                param.loc, "default value for parameter '" + param.name + "'");
            } else {
                report(loc, "missing argument '" + param.name + "' in call to '" + fn.name +
                                "'");
            }
        }

        Type result = returnTypeOf(fn);
        return result;
    }

    void checkConstructor(const TypeDecl& decl, const std::vector<Type>& argTypes,
                          const std::vector<std::string>& argNames, SourceLoc loc) {
        std::vector<bool> used(argTypes.size(), false);
        std::size_t positional = 0;
        for (const auto& field : decl.fields) {
            Type expected = field.hasType ? typeFromSpec(field.type) : makeUnknown();
            int matched = -1;
            for (std::size_t i = 0; i < argNames.size(); ++i) {
                if (argNames[i] == field.name) {
                    matched = static_cast<int>(i);
                    break;
                }
            }
            if (matched < 0) {
                while (positional < argTypes.size() && used[positional]) ++positional;
                if (positional < argTypes.size()) matched = static_cast<int>(positional++);
            }
            if (matched >= 0) {
                used[static_cast<std::size_t>(matched)] = true;
                checkAssignable(expected, argTypes[static_cast<std::size_t>(matched)],
                                hasExplicitQualifier(field.type), loc,
                                "field '" + field.name + "' of '" + decl.name + "'");
            } else if (!field.defaultValue) {
                report(loc, "missing field '" + field.name + "' in '" + decl.name + ".new'");
            }
        }
        for (std::size_t i = 0; i < used.size(); ++i) {
            if (!used[i]) {
                report(loc, "too many constructor arguments for type '" + decl.name + "'");
                break;
            }
        }
    }

    // ---- builtins ------------------------------------------------------

    bool isBuiltinPath(const std::string& path) const {
        if (path.find('.') == std::string::npos) {
            static const std::unordered_set<std::string> globals = {
                "nz", "na", "fixnan", "plot", "plotshape", "plotchar", "plotcandle",
                "plotbar", "bgcolor", "hline", "fill", "alert", "alertcondition",
                "runtime.error", "request.security", "year", "month", "dayofmonth",
                "hour", "minute", "second", "dayofweek",
            };
            return globals.count(path) != 0;
        }
        auto dot = path.find('.');
        std::string ns = path.substr(0, dot);
        static const std::unordered_set<std::string> namespaces = {
            "ta", "math", "array", "map", "str", "color", "input", "label",
            "line", "box", "table", "linefill",
        };
        return namespaces.count(ns) != 0;
    }

    Type checkBuiltinCall(const std::string& path, const std::vector<Type>& args,
                          const std::vector<std::string>& names,
                          const std::vector<TypeSpec>& generics, SourceLoc loc) {
        (void)names;
        if (path.rfind("ta.", 0) == 0) {
            return taType(path, args, loc);
        }
        if (path.rfind("math.", 0) == 0) {
            if (args.empty()) return makeUnknown();
            if (!isUnknown(args[0]) && !isNa(args[0]) && !isNumeric(args[0]) &&
                path != "math.round") {
                report(loc, "math." + path.substr(5) + " expects a number, got " +
                                typeToString(args[0]));
            }
            if (path == "math.isfinite" || path == "math.isnan" || path == "math.isinf") {
                return makeType(TypeKind::Bool, args.empty() ? Qualifier::Series
                                                             : args[0].qualifier);
            }
            if (path == "math.min" || path == "math.max" || path == "math.abs") {
                Type result = args.empty() ? makeUnknown() : args[0];
                for (const auto& arg : args) result = unify(result, arg);
                return result;
            }
            Qualifier q = args.empty() ? Qualifier::Series : args[0].qualifier;
            return makeType(TypeKind::Float, q);
        }
        if (path.rfind("array.", 0) == 0) {
            return arrayType(path, args, generics, loc);
        }
        if (path.rfind("map.", 0) == 0) {
            Type key = generics.size() > 0 ? typeFromSpec(generics[0]) : makeUnknown();
            Type value = generics.size() > 1 ? typeFromSpec(generics[1]) : makeUnknown();
            if (path == "map.new") return makeMap(std::move(key), std::move(value));
            if (path == "map.size") return makeType(TypeKind::Int);
            if (path == "map.get" || path == "map.remove") return value;
            if (path == "map.contains" || path == "map.keys" || path == "map.values") {
                if (path == "map.keys") return makeArray(std::move(key));
                if (path == "map.values") return makeArray(std::move(value));
                return makeType(TypeKind::Bool);
            }
            return makeType(TypeKind::Void);
        }
        if (path.rfind("str.", 0) == 0) {
            if (path == "str.length") return makeType(TypeKind::Int);
            if (path == "str.tonumber") return makeType(TypeKind::Float);
            if (path == "str.contains" || path == "str.startswith" ||
                path == "str.endswith") {
                return makeType(TypeKind::Bool);
            }
            if (path == "str.split") return makeArray(makeType(TypeKind::String));
            return makeType(TypeKind::String);
        }
        if (path == "color.new" || path == "color.rgb") return makeType(TypeKind::Color);

        if (path.rfind("label.", 0) == 0) return drawingType("label", path, args, loc);
        if (path.rfind("line.", 0) == 0) return drawingType("line", path, args, loc);
        if (path.rfind("box.", 0) == 0) return drawingType("box", path, args, loc);
        if (path.rfind("table.", 0) == 0) return drawingType("table", path, args, loc);
        if (path.rfind("linefill.", 0) == 0) return drawingType("linefill", path, args, loc);

        if (path == "plot" || path == "plotshape" || path == "plotchar" ||
            path == "plotcandle" || path == "plotbar" || path == "bgcolor" ||
            path == "hline" || path == "fill" || path == "alert" ||
            path == "alertcondition" || path == "runtime.error") {
            return makeType(TypeKind::Void);
        }
        if (path.rfind("input.", 0) == 0) {
            if (path == "input.int") return makeType(TypeKind::Int);
            if (path == "input.float" || path == "input.price") {
                return makeType(TypeKind::Float);
            }
            if (path == "input.bool") return makeType(TypeKind::Bool);
            if (path == "input.color") return makeType(TypeKind::Color);
            return makeType(TypeKind::String);
        }
        if (path == "request.security") {
            if (args.size() > 2) return args[2];
            return makeUnknown();
        }
        if (path == "na") return makeType(TypeKind::Bool);
        if (path == "nz") {
            if (args.size() >= 2) {
                Type result = isNa(args[0]) ? args[1] : unify(args[0], args[1]);
                return result;
            }
            return args.empty() ? makeUnknown() : args[0];
        }
        if (path == "fixnan") return args.empty() ? makeUnknown() : args[0];
        if (path == "year" || path == "month" || path == "dayofmonth" || path == "hour" ||
            path == "minute" || path == "second" || path == "dayofweek") {
            return makeType(TypeKind::Int);
        }
        if (path == "syminfo.tickerid" || path == "syminfo.ticker" ||
            path == "syminfo.currency" || path == "syminfo.root" ||
            path == "syminfo.period") {
            return makeType(TypeKind::String, Qualifier::Simple);
        }
        if (path == "syminfo.mintick") return makeType(TypeKind::Float, Qualifier::Simple);
        return makeUnknown();
    }

    Type taType(const std::string& path, const std::vector<Type>& args, SourceLoc loc) {
        auto checkNumeric = [&](std::size_t index, const char* what) {
            if (index < args.size() && !isUnknown(args[index]) && !isNa(args[index]) &&
                !isNumeric(args[index])) {
                report(loc, "ta." + path.substr(3) + " " + what + " must be numeric, got " +
                                typeToString(args[index]));
            }
        };
        if (path == "ta.barssince") {
            if (!args.empty() && !isUnknown(args[0]) && !isNa(args[0]) &&
                args[0].kind != TypeKind::Bool) {
                report(loc, "ta.barssince condition must be bool, got " +
                                typeToString(args[0]));
            }
        } else if (path == "ta.valuewhen") {
            if (!args.empty() && !isUnknown(args[0]) && !isNa(args[0]) &&
                args[0].kind != TypeKind::Bool) {
                report(loc, "ta.valuewhen condition must be bool, got " +
                                typeToString(args[0]));
            }
            if (args.size() > 1 && !isUnknown(args[1]) && !isNa(args[1]) &&
                !isNumeric(args[1])) {
                report(loc, "ta.valuewhen source must be numeric, got " +
                                typeToString(args[1]));
            }
        } else if (path == "ta.pivothigh" || path == "ta.pivotlow") {
            // Accept both source/left/right and left/right overloads.
        } else if (path != "ta.crossover" && path != "ta.crossunder" &&
                   path != "ta.cross" && path != "ta.rising" &&
                   path != "ta.falling") {
            checkNumeric(0, "source");
        }
        if (path != "ta.vwap") checkNumeric(1, "second argument");
        if (path == "ta.macd" || path == "ta.bb" || path == "ta.dmi" || path == "ta.kc") {
            return makeTuple(
                {makeType(TypeKind::Float), makeType(TypeKind::Float), makeType(TypeKind::Float)});
        }
        if (path == "ta.supertrend") {
            return makeTuple({makeType(TypeKind::Float), makeType(TypeKind::Float)});
        }
        if (path == "ta.vwap" && args.size() > 2) {
            return makeTuple(
                {makeType(TypeKind::Float), makeType(TypeKind::Float), makeType(TypeKind::Float)});
        }
        if (path == "ta.crossover" || path == "ta.crossunder" || path == "ta.cross" ||
            path == "ta.rising" || path == "ta.falling") {
            return makeType(TypeKind::Bool);
        }
        if (path == "ta.highestbars" || path == "ta.lowestbars") return makeType(TypeKind::Int);
        return makeType(TypeKind::Float);
    }

    Type arrayType(const std::string& path, const std::vector<Type>& args,
                   const std::vector<TypeSpec>& generics, SourceLoc loc) {
        Type element;
        if (!generics.empty()) element = typeFromSpec(generics[0]);
        else if (!args.empty() && args[0].kind == TypeKind::Array && args[0].first) {
            element = *args[0].first;
        } else if (path == "array.from" && !args.empty()) {
            element = args[0];
            for (const auto& arg : args) element = unify(element, arg);
        } else {
            element = makeUnknown();
        }

        auto checkFirstArray = [&]() {
            if (!args.empty() && !isUnknown(args[0]) && args[0].kind != TypeKind::Array) {
                report(loc, path + " expects an array, got " + typeToString(args[0]));
            }
        };

        if (path == "array.new") return makeArray(element);
        if (path == "array.from") return makeArray(element);
        if (path == "array.size") {
            checkFirstArray();
            return makeType(TypeKind::Int);
        }
        if (path == "array.push" || path == "array.set" || path == "array.insert" ||
            path == "array.unshift") {
            checkFirstArray();
            std::size_t valueIndex = (path == "array.set" || path == "array.insert") ? 2 : 1;
            if (valueIndex < args.size() && !isUnknown(element)) {
                checkAssignable(element, args[valueIndex], false, loc,
                                "value stored in " + path);
            }
            return path == "array.set" || path == "array.insert" || path == "array.push" ||
                           path == "array.unshift"
                       ? makeType(TypeKind::Void)
                       : makeUnknown();
        }
        if (path == "array.get" || path == "array.remove" || path == "array.pop" ||
            path == "array.shift" || path == "array.first" || path == "array.last") {
            checkFirstArray();
            return element;
        }
        if (path == "array.includes" || path == "array.indexof" ||
            path == "array.lastindexof") {
            checkFirstArray();
            return path == "array.includes" ? makeType(TypeKind::Bool)
                                            : makeType(TypeKind::Int);
        }
        if (path == "array.slice" || path == "array.copy" || path == "array.concat") {
            return makeArray(element);
        }
        if (path == "array.sum" || path == "array.avg" || path == "array.min" ||
            path == "array.max" || path == "array.stdev") {
            checkFirstArray();
            return makeType(TypeKind::Float);
        }
        if (path == "array.join") return makeType(TypeKind::String);
        if (path == "array.clear" || path == "array.reverse" || path == "array.sort" ||
            path == "array.fill") {
            checkFirstArray();
            return makeType(TypeKind::Void);
        }
        return makeUnknown();
    }

    Type drawingType(const std::string& kind, const std::string& path,
                     const std::vector<Type>& args, SourceLoc loc) {
        (void)args;
        (void)loc;
        std::string action = path.substr(kind.size() + 1);
        if (action == "new") return makeNamed(TypeKind::Object, kind);
        if (action == "delete" || action == "set_x" || action == "set_y" ||
            action == "set_xy" || action == "set_x1" || action == "set_x2" ||
            action == "set_y1" || action == "set_y2" || action == "set_xy1" ||
            action == "set_xy2" || action == "set_left" || action == "set_right" ||
            action == "set_top" || action == "set_bottom" || action == "set_lefttop" ||
            action == "set_rightbottom" || action == "set_text" || action == "set_color" ||
            action == "set_style" || action == "set_textcolor" || action == "set_size" ||
            action == "set_tooltip" || action == "set_xloc" || action == "set_yloc" ||
            action == "set_border_color" || action == "set_border_width" ||
            action == "set_border_style" || action == "set_bgcolor" || action == "set_extend" ||
            action == "set_width" || action == "cell" || action == "clear" ||
            action == "merge" || action == "set_frame_color" || action == "set_frame_width" ||
            action == "set_position") {
            return makeType(TypeKind::Void);
        }
        if (action == "get_x" || action == "get_x1" || action == "get_x2" ||
            action == "get_left" || action == "get_right" || action == "get_width" ||
            action == "get_border_width" || action == "get_rows" ||
            action == "get_columns") {
            return makeType(TypeKind::Int);
        }
        if (action == "get_y" || action == "get_y1" || action == "get_y2" ||
            action == "get_top" || action == "get_bottom" || action == "get_price") {
            return makeType(TypeKind::Float);
        }
        if (action == "get_color" || action == "get_textcolor" ||
            action == "get_border_color" || action == "get_bgcolor" ||
            action == "get_frame_color") {
            return makeType(TypeKind::Color);
        }
        if (action == "get_text" || action == "get_style" || action == "get_size" ||
            action == "get_tooltip" || action == "get_xloc" || action == "get_yloc" ||
            action == "get_extend" || action == "get_position") {
            return makeType(TypeKind::String);
        }
        if (kind == "linefill" && (action == "get_line1" || action == "get_line2")) {
            return makeNamed(TypeKind::Object, "line");
        }
        return makeUnknown();
    }

    bool builtinConstantType(const std::string& name, Type& out) const {
        auto isOneOf = [&](std::initializer_list<const char*> prefixes) {
            for (const char* prefix : prefixes) {
                if (name.rfind(prefix, 0) == 0) return true;
            }
            return false;
        };
        if (isOneOf({"color."})) {
            out = makeType(TypeKind::Color, Qualifier::Const);
            return true;
        }
        if (isOneOf({"plot.", "shape.", "location.", "size.", "alert.", "session.",
                     "barmerge.", "xloc.", "yloc.", "text.", "extend.", "label.",
                     "line.", "box.", "table.", "position.", "strategy."})) {
            if (name == "label.all" || name == "line.all" || name == "box.all" ||
                name == "table.all" || name == "linefill.all") {
                std::string kind = name.substr(0, name.find('.'));
                out = makeArray(makeNamed(TypeKind::Object, kind, Qualifier::Const),
                                Qualifier::Const);
                return true;
            }
            if (name == "strategy.equity" || name == "strategy.netprofit") {
                out = makeType(TypeKind::Float);
                return true;
            }
            out = makeType(TypeKind::String, Qualifier::Const);
            return true;
        }
        if (name == "math.pi" || name == "math.e" || name == "math.phi") {
            out = makeType(TypeKind::Float, Qualifier::Const);
            return true;
        }
        if (name == "ta.tr" || name == "ta.obv") {
            out = makeType(TypeKind::Float);
            return true;
        }
        if (isOneOf({"barstate."})) {
            out = makeType(TypeKind::Bool);
            return true;
        }
        if (name == "syminfo.mintick") {
            out = makeType(TypeKind::Float, Qualifier::Simple);
            return true;
        }
        if (isOneOf({"syminfo."})) {
            out = makeType(TypeKind::String, Qualifier::Simple);
            return true;
        }
        if (name == "timeframe.multiplier") {
            out = makeType(TypeKind::Float, Qualifier::Simple);
            return true;
        }
        if (isOneOf({"timeframe."})) {
            out = makeType(TypeKind::String, Qualifier::Simple);
            return true;
        }
        return false;
    }

    // ---- statements ----------------------------------------------------

    Type checkStatements(const std::vector<StmtPtr>& statements) {
        Type last = makeType(TypeKind::Na, Qualifier::Const);
        for (const auto& stmt : statements) {
            if (stmt) last = checkStmt(*stmt);
        }
        return last;
    }

    Type checkStmt(const Stmt& stmt) {
        switch (stmt.kind) {
            case StmtKind::Import: return makeType(TypeKind::Void);
            case StmtKind::EnumDecl:
            case StmtKind::TypeDecl: return makeType(TypeKind::Void);
            case StmtKind::FunctionDecl:
                if (stmt.function) checkFunction(*stmt.function);
                return makeType(TypeKind::Void);
            case StmtKind::VarDecl: return checkVarDecl(stmt);
            case StmtKind::Assign: return checkAssign(stmt);
            case StmtKind::ExprStmt:
                return stmt.expr ? checkExpr(*stmt.expr) : makeType(TypeKind::Void);
            case StmtKind::If: {
                if (stmt.condition) {
                    checkCondition(checkExpr(*stmt.condition), stmt.condition->loc,
                                   "if condition");
                }
                Type thenType = checkStatements(stmt.thenBody);
                Type elseType = stmt.hasElse ? checkStatements(stmt.elseBody)
                                             : makeType(TypeKind::Na, Qualifier::Const);
                return unify(thenType, elseType);
            }
            case StmtKind::For: {
                pushScope();
                checkForBinding(stmt.loopVar, stmt.loopVars, stmt.isForIn, stmt.isTupleLoop,
                                stmt.from.get(), stmt.to.get(), stmt.by.get(),
                                stmt.iterable.get(), stmt.loc);
                Type body = checkStatements(stmt.body);
                popScope();
                return body;
            }
            case StmtKind::While: {
                if (stmt.condition) {
                    checkCondition(checkExpr(*stmt.condition), stmt.condition->loc,
                                   "while condition");
                }
                return checkStatements(stmt.body);
            }
            case StmtKind::Break:
            case StmtKind::Continue: return makeType(TypeKind::Void);
            case StmtKind::Once: {
                if (stmt.condition) {
                    checkCondition(checkExpr(*stmt.condition), stmt.condition->loc,
                                   "once condition");
                }
                return checkStatements(stmt.onceBody);
            }
            case StmtKind::TupleAssign: return checkTupleAssign(stmt);
            case StmtKind::Block: return checkStatements(stmt.body);
        }
        return makeType(TypeKind::Void);
    }

    Type checkVarDecl(const Stmt& stmt) {
        Type last = makeType(TypeKind::Na, Qualifier::Const);
        for (const auto& item : stmt.vars) {
            Type declared = item.hasType ? typeFromSpec(item.type) : makeUnknown();
            bool explicitQualifier = item.hasType && !item.type.qualifier.empty();
            if (!item.qualifier.empty()) {
                declared.qualifier = qualifierFromText(item.qualifier, declared.qualifier);
                explicitQualifier = true;
            }
            Type value = item.init ? checkExpr(*item.init) : makeType(TypeKind::Na);
            Type finalType = declared;
            if (item.hasType) {
                checkAssignable(declared, value, explicitQualifier, item.loc,
                                "initializer for '" + item.name + "'");
                if (!explicitQualifier) {
                    finalType.qualifier = maxQualifier(declared.qualifier, value.qualifier);
                }
            } else {
                finalType = value;
            }
            declare(item.name, finalType, explicitQualifier, item.isVar || item.isVarip,
                    item.loc);
            last = finalType;
        }
        return last;
    }

    Type checkAssign(const Stmt& stmt) {
        if (!stmt.target || !stmt.value) return makeUnknown();
        Type rhs = checkExpr(*stmt.value);
        Type target = checkAssignTarget(*stmt.target, rhs, stmt.assignOp.empty() ? "="
                                                                                : stmt.assignOp,
                                         stmt.loc, false);
        return stmt.assignOp == "=" ? rhs : target;
    }

    Type checkAssignTarget(const Expr& target, Type rhs, const std::string& op,
                           SourceLoc loc, bool compound) {
        if (compound) {
            std::string binaryOp = op;
            if (!binaryOp.empty() && binaryOp.back() == '=') binaryOp.pop_back();
            Type current = checkExpr(target);
            if (!binaryOp.empty()) {
                // Type-level binary operation on the already-computed types.
                if (binaryOp == "+" && (isStringLike(current) || isStringLike(rhs))) {
                    rhs = makeType(TypeKind::String);
                } else if (isNumeric(current) && isNumeric(rhs)) {
                    // handled below
                } else if (!isUnknown(current) && !isUnknown(rhs) && !isNa(current) &&
                           !isNa(rhs)) {
                    report(loc, "operator '" + binaryOp + "' cannot be applied to " +
                                    typeToString(current) + " and " + typeToString(rhs));
                }
            }
        }

        if (target.kind == ExprKind::Identifier) {
            auto var = findVar(target.text);
            if (!var) {
                Type inferred = rhs;
                declare(target.text, inferred, false, false, target.loc);
                return inferred;
            }
            if (var->isConst) {
                report(target.loc, "cannot reassign const variable '" + target.text + "'");
                return var->type;
            }
            checkAssignable(var->type, rhs, var->explicitQualifier, target.loc,
                            "variable '" + target.text + "'");
            if (!var->explicitQualifier) {
                var->type = unify(var->type, rhs);
                var->type.qualifier = maxQualifier(var->type.qualifier, rhs.qualifier);
            }
            return var->type;
        }
        if (target.kind == ExprKind::Member) {
            Type object = checkExpr(*target.children[0]);
            if (isUnknown(object)) return rhs;
            if (object.kind == TypeKind::Object) {
                auto typeIt = typeFields_.find(object.name);
                if (typeIt != typeFields_.end()) {
                    auto fieldIt = typeIt->second.find(target.text);
                    if (fieldIt != typeIt->second.end()) {
                        checkAssignable(fieldIt->second.type, rhs,
                                        hasExplicitQualifier(TypeSpec{}), target.loc,
                                        "field '" + target.text + "'");
                        return fieldIt->second.type;
                    }
                }
                report(target.loc, "type '" + object.name + "' has no field '" + target.text +
                                       "'");
                return rhs;
            }
            return rhs;
        }
        if (target.kind == ExprKind::Index) {
            Type base = checkExpr(*target.children[0]);
            if (base.kind == TypeKind::Array && base.first) {
                checkAssignable(*base.first, rhs, false, target.loc, "array element");
                return *base.first;
            }
            if (base.kind == TypeKind::Map && base.second) {
                checkAssignable(*base.second, rhs, false, target.loc, "map value");
                return *base.second;
            }
            return rhs;
        }
        return rhs;
    }

    Type checkTupleAssign(const Stmt& stmt) {
        Type rhs = stmt.value ? checkExpr(*stmt.value) : makeUnknown();
        std::vector<Type> elements;
        if (rhs.kind == TypeKind::Tuple) {
            elements = rhs.tuple;
        } else if (rhs.kind == TypeKind::Array && rhs.first) {
            elements.assign(stmt.tupleNames.size(), *rhs.first);
        } else if (!isUnknown(rhs)) {
            elements.assign(stmt.tupleNames.size(), rhs);
        }
        if (rhs.kind == TypeKind::Tuple && rhs.tuple.size() != stmt.tupleNames.size()) {
            report(stmt.loc, "tuples of different sizes cannot be assigned (" +
                                 std::to_string(rhs.tuple.size()) + " values to " +
                                 std::to_string(stmt.tupleNames.size()) + " names)");
        }
        Type last = makeType(TypeKind::Na, Qualifier::Const);
        for (std::size_t i = 0; i < stmt.tupleNames.size(); ++i) {
            Type value = i < elements.size() ? elements[i] : makeUnknown();
            auto var = findVar(stmt.tupleNames[i]);
            if (var) {
                checkAssignable(var->type, value, var->explicitQualifier, stmt.loc,
                                "variable '" + stmt.tupleNames[i] + "'");
                if (!var->explicitQualifier) var->type = unify(var->type, value);
            } else {
                declare(stmt.tupleNames[i], value, false, false, stmt.loc);
            }
            last = value;
        }
        return last;
    }

    void checkForBinding(const std::string& loopVar, const std::vector<std::string>& loopVars,
                         bool isForIn, bool isTupleLoop, const Expr* from, const Expr* to,
                         const Expr* by, const Expr* iterable, SourceLoc loc) {
        if (isForIn) {
            Type collection = iterable ? checkExpr(*iterable) : makeUnknown();
            Type element = makeUnknown();
            if (collection.kind == TypeKind::Array && collection.first) {
                element = *collection.first;
            } else if (collection.kind == TypeKind::Map && collection.first) {
                element = *collection.first;
            } else if (collection.kind == TypeKind::String) {
                element = makeType(TypeKind::String);
            }
            if (isTupleLoop) {
                std::vector<Type> parts;
                if (element.kind == TypeKind::Tuple) {
                    parts = element.tuple;
                } else if (element.kind == TypeKind::Array && element.first) {
                    parts.assign(loopVars.size(), *element.first);
                }
                for (std::size_t i = 0; i < loopVars.size(); ++i) {
                    Type type = i < parts.size() ? parts[i] : makeUnknown();
                    declare(loopVars[i], type, false, false, loc);
                }
            } else {
                if (!loopVar.empty()) declare(loopVar, element, false, false, loc);
            }
            return;
        }

        Type start = from ? checkExpr(*from) : makeUnknown();
        Type end = to ? checkExpr(*to) : makeUnknown();
        if (by) {
            Type step = checkExpr(*by);
            if (!isUnknown(step) && !isNa(step) && !isNumeric(step)) {
                report(by->loc, "for loop step must be numeric, got " + typeToString(step));
            }
        }
        if (!isUnknown(start) && !isNa(start) && !isNumeric(start)) {
            report(loc, "for loop start must be numeric, got " + typeToString(start));
        }
        if (!isUnknown(end) && !isNa(end) && !isNumeric(end)) {
            report(loc, "for loop end must be numeric, got " + typeToString(end));
        }
        TypeKind kind = (start.kind == TypeKind::Int && end.kind == TypeKind::Int)
                            ? TypeKind::Int
                            : TypeKind::Float;
        declare(loopVar, makeType(kind, Qualifier::Series), false, false, loc);
    }

    void checkFunction(const FunctionDecl& fn) {
        if (checkedFunctions_.count(&fn)) return;
        checkedFunctions_.insert(&fn);

        pushScope();
        for (const auto& param : fn.params) {
            declare(param.name, paramType(param),
                    hasExplicitQualifier(param.type) || !param.qualifier.empty(), false,
                    param.loc);
            if (param.defaultValue) {
                Type fallback = checkExpr(*param.defaultValue);
                checkAssignable(paramType(param), fallback,
                                hasExplicitQualifier(param.type) || !param.qualifier.empty(),
                                param.loc,
                                "default value for parameter '" + param.name + "'");
            }
        }

        Type body = checkStatements(fn.body);
        if (fn.hasReturnType) {
            Type declared = typeFromSpec(fn.returnType);
            if (!fn.returnQualifier.empty()) {
                declared.qualifier =
                    qualifierFromText(fn.returnQualifier, declared.qualifier);
            }
            if (declared.kind != TypeKind::Void) {
                checkAssignable(declared, body, hasExplicitQualifier(fn.returnType) ||
                                                        !fn.returnQualifier.empty(),
                                fn.loc, "return value of function '" + fn.name + "'");
            }
            functionReturns_[&fn] = declared;
        } else {
            functionReturns_[&fn] = body;
        }
        popScope();
    }

    Program& program_;
    DiagnosticBag& diagnostics_;
    TypeCheckOptions options_;
    std::vector<Scope> scopes_;
    std::unordered_map<std::string, const FunctionDecl*> functionDecls_;
    std::unordered_map<const FunctionDecl*, Type> functionReturns_;
    std::unordered_set<const FunctionDecl*> checkedFunctions_;
    std::unordered_map<std::string, const TypeDecl*> typeDecls_;
    std::unordered_map<std::string, std::unordered_map<std::string, FieldInfo>> typeFields_;
    std::unordered_map<std::string, const EnumDecl*> enumDecls_;
};

}  // namespace

void typeCheck(Program& program, DiagnosticBag& diagnostics, TypeCheckOptions options) {
    Checker checker(program, diagnostics, options);
    checker.run();
}

}  // namespace pine
