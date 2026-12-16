#include "pine/compiler.hpp"

#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "pine/lexer.hpp"
#include "pine/parser.hpp"
#include "pine/typecheck.hpp"

namespace pine {
namespace {

std::string displayName(const std::string& kind, const std::string& name) {
    return kind + " '" + name + "'";
}

class ProgramValidator {
public:
    explicit ProgramValidator(DiagnosticBag& diagnostics) : diagnostics_(diagnostics) {}

    void validate(Program& program) {
        const std::string& file = program.filename;
        for (const auto& stmt : program.statements) {
            (void)file;
            if (!stmt) continue;
            switch (stmt->kind) {
                case StmtKind::FunctionDecl:
                    if (stmt->function) validateFunction(*stmt->function);
                    break;
                case StmtKind::TypeDecl:
                    if (stmt->typeDecl) validateType(*stmt->typeDecl);
                    break;
                case StmtKind::EnumDecl:
                    if (stmt->enumDecl) validateEnum(*stmt->enumDecl);
                    break;
                case StmtKind::VarDecl:
                    for (const auto& item : stmt->vars) declare("variable", item.name, item.loc);
                    break;
                default:
                    break;
            }
        }
    }

private:
    void declare(const std::string& kind, const std::string& name, SourceLoc loc) {
        if (name.empty()) return;
        auto it = names_.find(name);
        if (it != names_.end()) {
            diagnostics_.error("duplicate declaration of " + displayName(kind, name) +
                                   "; already declared as " + it->second,
                               loc);
            return;
        }
        names_.emplace(name, kind);
    }

    void validateFunction(const FunctionDecl& fn) {
        declare(fn.isMethod ? "method" : "function", fn.name, fn.loc);
        std::unordered_set<std::string> params;
        for (std::size_t i = 0; i < fn.params.size(); ++i) {
            const Param& param = fn.params[i];
            if (!params.insert(param.name).second) {
                diagnostics_.error("duplicate parameter '" + param.name + "' in '" + fn.name + "'",
                                   param.loc);
            }
            if (param.hasType && param.type.empty()) {
                diagnostics_.error("invalid type for parameter '" + param.name + "'", param.loc);
            }
        }
    }

    void validateType(const TypeDecl& type) {
        declare("type", type.name, type.loc);
        if (type.fields.empty()) {
            diagnostics_.warning("type '" + type.name + "' has no fields", type.loc);
        }
        std::unordered_set<std::string> fields;
        for (const auto& field : type.fields) {
            if (!fields.insert(field.name).second) {
                diagnostics_.error("duplicate field '" + field.name + "' in type '" + type.name + "'",
                                   field.loc);
            }
            if (!field.hasType) {
                diagnostics_.warning("field '" + field.name + "' of type '" + type.name +
                                         "' has no explicit type",
                                     field.loc);
            }
        }
    }

    void validateEnum(const EnumDecl& decl) {
        declare("enum", decl.name, decl.loc);
        if (decl.members.empty()) {
            diagnostics_.warning("enum '" + decl.name + "' has no members", decl.loc);
        }
        std::unordered_set<std::string> members;
        for (const auto& member : decl.members) {
            if (!members.insert(member.name).second) {
                diagnostics_.error(
                    "duplicate member '" + member.name + "' in enum '" + decl.name + "'",
                    member.loc);
            }
        }
    }

    DiagnosticBag& diagnostics_;
    std::unordered_map<std::string, std::string> names_;
};

}  // namespace

CompileResult Compiler::compile(std::string_view source, std::string filename,
                                CompileOptions options) const {
    CompileResult result;

    LexResult lexed = lex(source, filename);
    result.version = lexed.version;
    result.strategyAlertMessage = lexed.strategyAlertMessage;
    result.diagnostics.append(lexed.diagnostics);

    Parser parser;
    ParseResult parsed =
        parser.parseTokens(std::move(lexed.tokens), filename, result.version,
                           std::move(lexed.strategyAlertMessage));
    result.diagnostics.append(parsed.diagnostics);

    if (!parsed.program) {
        return result;
    }

    parsed.program->filename = filename;
    parsed.program->version = result.version;

    if (options.validate) {
        ProgramValidator validator(result.diagnostics);
        validator.validate(*parsed.program);
        typeCheck(*parsed.program, result.diagnostics);
    }

    if (result.version == 0) {
        if (!options.allowMissingVersion) {
            result.diagnostics.error("missing //@version annotation", {}, filename);
        } else {
            result.diagnostics.warning("missing //@version annotation; assuming v5", {}, filename);
        }
        result.version = 5;
        parsed.program->version = 5;
    } else if (result.version != 5 && result.version != 6) {
        result.diagnostics.warning("script declares version " + std::to_string(result.version) +
                                       "; this compiler targets v5/v6",
                                   {}, filename);
    }

    result.program = std::move(parsed.program);
    return result;
}

CompileResult compile(std::string_view source, std::string filename, CompileOptions options) {
    return Compiler().compile(source, filename, options);
}

}  // namespace pine
