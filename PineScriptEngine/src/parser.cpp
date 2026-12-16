#include "pine/parser.hpp"

#include <algorithm>
#include <sstream>
#include <utility>

#include "pine/lexer.hpp"

namespace pine {
namespace {

struct ParseError {
    SourceLoc loc;
    std::string message;
};

bool isQualifierWord(std::string_view s) {
    return s == "const" || s == "simple" || s == "series";
}

bool isMemberNameToken(const Token& t) {
    return t.type == TokenType::Identifier || t.type == TokenType::Keyword;
}

bool isLineEnd(TokenType t) {
    return t == TokenType::Newline || t == TokenType::Dedent || t == TokenType::EndOfFile;
}

struct ForSpec {
    std::string loopVar;
    std::vector<std::string> loopVars;
    bool isForIn = false;
    bool isTupleLoop = false;
    ExprPtr from;
    ExprPtr to;
    ExprPtr by;
    ExprPtr iterable;
};

class ParserImpl {
public:
    ParserImpl(std::vector<Token> tokens, std::string filename, int version,
               std::string strategyAlertMessage)
        : tokens_(std::move(tokens)),
          filename_(std::move(filename)),
          version_(version),
          strategyAlertMessage_(std::move(strategyAlertMessage)) {}

    std::shared_ptr<Program> parse() {
        auto program = std::make_shared<Program>();
        program_ = program;
        program->version = version_;
        program->filename = filename_;

        try {
            while (!check(TokenType::EndOfFile)) {
                if (match(TokenType::Newline) || match(TokenType::Dedent)) continue;
                auto line = parseStatementLine(true);
                for (auto& s : line) {
                    registerDeclaration(*s);
                    program->statements.push_back(std::move(s));
                }
            }
        } catch (const ParseError& e) {
            diagnostics_.error(e.message, e.loc, filename_);
        }

        program_ = nullptr;
        return program;
    }

    DiagnosticBag& diagnostics() { return diagnostics_; }

private:
    // ---- token helpers -------------------------------------------------
    const Token& peek(std::size_t lookahead = 0) const {
        std::size_t idx = pos_ + lookahead;
        if (idx >= tokens_.size()) return tokens_.back();
        return tokens_[idx];
    }

    bool check(TokenType type) const { return peek().type == type; }
    bool checkKeyword(std::string_view word) const { return peek().isKeyword(word); }
    bool checkIdentifier(std::string_view word) const { return peek().isIdentifier(word); }

    const Token& advance() {
        const Token& t = tokens_[pos_];
        if (pos_ + 1 < tokens_.size()) ++pos_;
        return t;
    }

    bool match(TokenType type) {
        if (!check(type)) return false;
        advance();
        return true;
    }

    bool matchKeyword(std::string_view word) {
        if (!checkKeyword(word)) return false;
        advance();
        return true;
    }

    const Token& expect(TokenType type, const char* what) {
        if (!check(type)) {
            std::ostringstream msg;
            msg << "expected " << what << ", found " << peek().describe();
            fail(peek(), msg.str());
        }
        return advance();
    }

    const Token& expectIdentifier(const char* what = "identifier") {
        if (!check(TokenType::Identifier)) {
            std::ostringstream msg;
            msg << "expected " << what << ", found " << peek().describe();
            fail(peek(), msg.str());
        }
        return advance();
    }

    [[noreturn]] void fail(const Token& token, std::string message) const {
        throw ParseError{SourceLoc{token.line, token.column, token.offset}, std::move(message)};
    }

    static std::string joinPath(const std::vector<std::string>& parts) {
        std::string out;
        for (const auto& p : parts) {
            if (!out.empty()) out += '.';
            out += p;
        }
        return out;
    }

    void skipNewlines() {
        while (match(TokenType::Newline)) {
        }
    }

    // ---- types ---------------------------------------------------------
    bool tryParseTypeSpec(TypeSpec& out, bool allowQualifier = true) {
        std::size_t save = pos_;
        std::string qualifier;
        if (allowQualifier && check(TokenType::Identifier) &&
            isQualifierWord(peek().text)) {
            qualifier = advance().text;
        }
        if (!check(TokenType::Identifier)) {
            pos_ = save;
            return false;
        }

        TypeSpec spec;
        spec.qualifier = qualifier;
        while (true) {
            spec.path.push_back(advance().text);
            if (!match(TokenType::Dot)) break;
            if (!check(TokenType::Identifier)) {
                pos_ = save;
                return false;
            }
        }
        spec.name = joinPath(spec.path);

        if (match(TokenType::Less)) {
            while (true) {
                TypeSpec arg;
                if (!tryParseTypeSpec(arg, false)) {
                    pos_ = save;
                    return false;
                }
                spec.typeArgs.push_back(std::move(arg));
                if (!match(TokenType::Comma)) break;
            }
            if (!match(TokenType::Greater)) {
                pos_ = save;
                return false;
            }
        }

        while (match(TokenType::LBracket)) {
            if (!match(TokenType::RBracket)) {
                pos_ = save;
                return false;
            }
            spec.isArray = true;
        }

        out = std::move(spec);
        return true;
    }

    TypeSpec expectTypeSpec(const char* what = "type") {
        TypeSpec spec;
        if (!tryParseTypeSpec(spec)) fail(peek(), std::string("expected ") + what);
        return spec;
    }

    // Detects `Type name = ...` without consuming anything.
    bool looksLikeTypedVarDecl() {
        std::size_t save = pos_;
        if (check(TokenType::Identifier) && isQualifierWord(peek().text)) advance();
        TypeSpec spec;
        bool ok = tryParseTypeSpec(spec) && check(TokenType::Identifier) &&
                  peek(1).type == TokenType::Assign;
        pos_ = save;
        return ok;
    }

    // ---- program / statement lines ------------------------------------
    std::vector<StmtPtr> parseStatementLine(bool topLevel) {
        std::vector<StmtPtr> out;
        bool lineDone = false;
        while (!check(TokenType::Newline) && !check(TokenType::Dedent) &&
               !check(TokenType::EndOfFile)) {
            auto core = parseStatementCore(topLevel);
            for (auto& s : core) out.push_back(std::move(s));

            if (blockConsumed_) {
                blockConsumed_ = false;
                lineDone = true;
                break;
            }
            if (match(TokenType::Comma)) continue;
            break;
        }

        if (check(TokenType::Newline)) {
            advance();
        } else if (!lineDone && !check(TokenType::Dedent) && !check(TokenType::EndOfFile)) {
            fail(peek(), "expected end of line after statement, found " + peek().describe());
        }
        blockConsumed_ = false;
        return out;
    }

    std::vector<StmtPtr> parseIndentedBlock() {
        skipNewlines();
        if (!match(TokenType::Indent)) {
            if (check(TokenType::Dedent) || check(TokenType::EndOfFile)) {
                blockConsumed_ = true;
                return {};
            }
            auto line = parseStatementLine(false);
            blockConsumed_ = true;
            return line;
        }

        std::vector<StmtPtr> out;
        while (!check(TokenType::Dedent) && !check(TokenType::EndOfFile)) {
            if (match(TokenType::Newline)) continue;
            auto line = parseStatementLine(false);
            for (auto& s : line) out.push_back(std::move(s));
        }
        expect(TokenType::Dedent, "DEDENT");
        blockConsumed_ = true;
        return out;
    }

    std::vector<StmtPtr> parseBlock() {
        if (check(TokenType::Newline)) {
            return parseIndentedBlock();
        }
        auto line = parseStatementLine(false);
        blockConsumed_ = true;
        return line;
    }

    std::vector<StmtPtr> parseInlineStatementSequence() {
        std::vector<StmtPtr> out;
        while (!check(TokenType::Newline) && !check(TokenType::Dedent) &&
               !check(TokenType::EndOfFile)) {
            auto core = parseStatementCore(false);
            for (auto& s : core) out.push_back(std::move(s));
            if (!match(TokenType::Comma)) break;
        }
        return out;
    }

    // ---- statement core ------------------------------------------------
    std::vector<StmtPtr> parseStatementCore(bool /*topLevel*/) {
        if (checkKeyword("export")) return parseExport();
        if (checkKeyword("import")) return parseImport();

        if (checkKeyword("type")) return parseTypeDecl(false);
        if (checkKeyword("enum")) return parseEnumDecl(false);
        if (checkKeyword("method")) return parseFunctionDecl(true, false);

        if (looksLikeFunctionDecl()) return parseFunctionDecl(false, false);

        if (checkKeyword("var") || checkKeyword("varip")) return parseVarDecl();

        if (isOnceStart()) return parseOnce();

        if (checkKeyword("if")) return parseIfStatement();
        if (checkKeyword("for")) return parseForStatement();
        if (checkKeyword("while")) return parseWhileStatement();
        if (checkKeyword("break")) {
            auto loc = peek().loc();
            advance();
            auto s = makeStmt(StmtKind::Break, loc);
            return one(std::move(s));
        }
        if (checkKeyword("continue")) {
            auto loc = peek().loc();
            advance();
            auto s = makeStmt(StmtKind::Continue, loc);
            return one(std::move(s));
        }

        if (looksLikeTypedVarDecl()) return parseTypedVarDecl();

        if (looksLikeTupleAssign()) return parseTupleAssign();

        return parseAssignmentOrExprStatement();
    }

    std::vector<StmtPtr> parseExport() {
        auto exportLoc = peek().loc();
        advance();  // export
        std::vector<StmtPtr> out;
        if (checkKeyword("type")) {
            out = parseTypeDecl(true);
        } else if (checkKeyword("enum")) {
            out = parseEnumDecl(true);
        } else if (checkKeyword("method")) {
            out = parseFunctionDecl(true, true);
        } else if (looksLikeFunctionDecl()) {
            out = parseFunctionDecl(false, true);
        } else {
            fail(peek(), "expected a function, method, type or enum declaration after 'export'");
        }
        if (!out.empty()) out.front()->loc = exportLoc;
        return out;
    }

    std::vector<StmtPtr> parseImport() {
        auto loc = peek().loc();
        advance();  // import
        std::string path;
        while (!isLineEnd(peek().type) && !checkKeyword("as")) {
            if (!path.empty() && peek().leadingSpace) break;
            path += advance().text;
        }
        if (path.empty()) fail(peek(), "expected import path");
        std::string alias;
        if (matchKeyword("as")) alias = expectIdentifier("import alias").text;

        auto s = makeStmt(StmtKind::Import, loc);
        s->import.path = path;
        s->import.alias = alias;
        s->import.loc = loc;
        return one(std::move(s));
    }

    std::vector<StmtPtr> parseEnumDecl(bool isExport) {
        auto loc = peek().loc();
        advance();  // enum
        auto name = expectIdentifier("enum name").text;

        auto decl = std::make_shared<EnumDecl>();
        decl->name = name;
        decl->isExport = isExport;
        decl->loc = loc;

        skipNewlines();
        expect(TokenType::Indent, "INDENT");
        while (!check(TokenType::Dedent) && !check(TokenType::EndOfFile)) {
            if (match(TokenType::Newline)) continue;
            auto memberLoc = peek().loc();
            auto memberName = expectIdentifier("enum member name").text;
            EnumMemberAst member;
            member.name = memberName;
            member.loc = memberLoc;
            if (match(TokenType::Assign)) {
                if (!check(TokenType::String)) fail(peek(), "expected string enum value");
                member.value = advance().text;
                member.hasValue = true;
            }
            decl->members.push_back(std::move(member));
            if (match(TokenType::Newline)) continue;
            if (!check(TokenType::Dedent)) {
                fail(peek(), "expected end of line after enum member");
            }
        }
        expect(TokenType::Dedent, "DEDENT");
        blockConsumed_ = true;

        auto s = makeStmt(StmtKind::EnumDecl, loc);
        s->enumDecl = std::move(decl);
        return one(std::move(s));
    }

    std::vector<StmtPtr> parseTypeDecl(bool isExport) {
        auto loc = peek().loc();
        advance();  // type
        auto name = expectIdentifier("type name").text;
        match(TokenType::Arrow);

        auto decl = std::make_shared<TypeDecl>();
        decl->name = name;
        decl->isExport = isExport;
        decl->loc = loc;

        skipNewlines();
        expect(TokenType::Indent, "INDENT");
        while (!check(TokenType::Dedent) && !check(TokenType::EndOfFile)) {
            if (match(TokenType::Newline)) continue;
            TypeFieldAst field;
            field.loc = peek().loc();
            if (matchKeyword("varip")) field.varip = true;

            std::size_t save = pos_;
            TypeSpec spec;
            if (tryParseTypeSpec(spec) && check(TokenType::Identifier)) {
                field.type = std::move(spec);
                field.hasType = true;
            } else {
                pos_ = save;
            }            field.name = expectIdentifier("field name").text;
            if (match(TokenType::Assign)) field.defaultValue = parseExpression();
            decl->fields.push_back(std::move(field));

            if (match(TokenType::Newline)) continue;
            if (!check(TokenType::Dedent)) {
                fail(peek(), "expected end of line after type field");
            }
        }
        expect(TokenType::Dedent, "DEDENT");
        blockConsumed_ = true;

        auto s = makeStmt(StmtKind::TypeDecl, loc);
        s->typeDecl = std::move(decl);
        return one(std::move(s));
    }

    bool looksLikeFunctionDecl() const {
        std::size_t p = pos_;
        if (p >= tokens_.size()) return false;
        if (tokens_[p].type == TokenType::Keyword && tokens_[p].text == "method") return false;

        // Scan to the first top-level '(' on this logical line.
        while (p < tokens_.size() && !isLineEnd(tokens_[p].type)) {
            TokenType t = tokens_[p].type;
            if (t == TokenType::LParen) break;
            if (t == TokenType::Assign || t == TokenType::ColonAssign || t == TokenType::Comma ||
                t == TokenType::Arrow || t == TokenType::EqualEqual || t == TokenType::LParen ||
                t == TokenType::LBracket) {
                return false;
            }
            ++p;
        }
        if (p >= tokens_.size() || tokens_[p].type != TokenType::LParen) return false;

        int depth = 0;
        while (p < tokens_.size()) {
            if (tokens_[p].type == TokenType::LParen) ++depth;
            if (tokens_[p].type == TokenType::RParen) {
                --depth;
                ++p;
                if (depth == 0) break;
                continue;
            }
            if (isLineEnd(tokens_[p].type)) return false;
            ++p;
        }
        if (depth != 0 || p >= tokens_.size()) return false;
        return tokens_[p].type == TokenType::Arrow;
    }

    std::vector<StmtPtr> parseFunctionDecl(bool isMethod, bool isExport) {
        auto loc = peek().loc();
        if (isMethod) advance();  // method

        TypeSpec returnType;
        bool hasReturnType = false;
        std::string returnQualifier;

        std::size_t save = pos_;
        if (check(TokenType::Identifier) && isQualifierWord(peek().text)) {
            returnQualifier = advance().text;
        }
        TypeSpec candidate;
        if (tryParseTypeSpec(candidate) && check(TokenType::Identifier)) {
            returnType = std::move(candidate);
            hasReturnType = true;
            if (!returnQualifier.empty()) returnType.qualifier = returnQualifier;
        } else {
            pos_ = save;
            returnQualifier.clear();
        }

        auto name = expectIdentifier("function name").text;
        expect(TokenType::LParen, "'('");

        auto decl = std::make_shared<FunctionDecl>();
        decl->name = name;
        decl->isMethod = isMethod;
        decl->isExport = isExport;
        decl->returnType = std::move(returnType);
        decl->hasReturnType = hasReturnType;
        decl->returnQualifier = returnQualifier;
        decl->loc = loc;
        decl->params = parseParamList();

        expect(TokenType::RParen, "')'");
        expect(TokenType::Arrow, "'=>'");

        if (check(TokenType::Newline)) {
            decl->body = parseIndentedBlock();
            decl->inlineBody = false;
        } else {
            decl->body = parseInlineStatementSequence();
            decl->inlineBody = true;
        }

        auto s = makeStmt(StmtKind::FunctionDecl, loc);
        s->function = std::move(decl);
        return one(std::move(s));
    }

    std::vector<Param> parseParamList() {
        std::vector<Param> params;
        while (!check(TokenType::RParen) && !check(TokenType::EndOfFile)) {
            if (match(TokenType::Comma)) {
                if (check(TokenType::RParen)) break;
                continue;
            }
            Param p;
            p.loc = peek().loc();
            if (check(TokenType::Identifier) && isQualifierWord(peek().text)) {
                p.qualifier = advance().text;
            }
            TypeSpec spec;
            std::size_t typeSave = pos_;
            if (tryParseTypeSpec(spec) && check(TokenType::Identifier)) {
                p.type = std::move(spec);
                p.hasType = true;
                if (!p.qualifier.empty()) p.type.qualifier = p.qualifier;
            } else {
                pos_ = typeSave;
            }
            p.name = expectIdentifier("parameter name").text;
            if (match(TokenType::Assign)) p.defaultValue = parseExpression();
            params.push_back(std::move(p));
            if (!match(TokenType::Comma)) break;
            if (check(TokenType::RParen)) break;
        }
        return params;
    }

    std::vector<StmtPtr> parseVarDecl() {
        auto loc = peek().loc();
        bool isVar = checkKeyword("var");
        bool isVarip = checkKeyword("varip");
        advance();

        auto s = makeStmt(StmtKind::VarDecl, loc);
        while (true) {
            VarDeclItem item;
            item.loc = peek().loc();
            item.isVar = isVar;
            item.isVarip = isVarip;
            item.qualifier = consumeQualifier();

            TypeSpec spec;
            std::size_t typeSave = pos_;
            if (tryParseTypeSpec(spec) && check(TokenType::Identifier)) {
                item.type = std::move(spec);
                item.hasType = true;
                if (!item.qualifier.empty()) item.type.qualifier = item.qualifier;
            } else {
                pos_ = typeSave;
            }
            item.name = expectIdentifier("variable name").text;
            expect(TokenType::Assign, "'='");
            item.init = parseExpression();
            s->vars.push_back(std::move(item));

            if (!check(TokenType::Comma)) break;
            if (!looksLikeDeclAfterComma()) break;
            advance();  // comma
            if (checkKeyword("var")) {
                advance();
            } else if (checkKeyword("varip")) {
                advance();
            }
        }
        return one(std::move(s));
    }

    std::vector<StmtPtr> parseTypedVarDecl() {
        auto loc = peek().loc();
        auto qualifier = consumeQualifier();
        auto type = expectTypeSpec("type");
        auto s = makeStmt(StmtKind::VarDecl, loc);

        while (true) {
            VarDeclItem item;
            item.loc = peek().loc();
            item.qualifier = qualifier;
            item.type = type;
            item.hasType = true;
            if (!qualifier.empty()) item.type.qualifier = qualifier;
            item.name = expectIdentifier("variable name").text;
            expect(TokenType::Assign, "'='");
            item.init = parseExpression();
            s->vars.push_back(std::move(item));

            if (!match(TokenType::Comma)) break;
            if (!(check(TokenType::Identifier) && peek(1).type == TokenType::Assign)) {
                --pos_;  // unconsume comma
                break;
            }
        }
        return one(std::move(s));
    }

    std::string consumeQualifier() {
        if (check(TokenType::Identifier) && isQualifierWord(peek().text)) {
            return advance().text;
        }
        return {};
    }

    bool looksLikeDeclAfterComma() const {
        std::size_t p = pos_ + 1;
        if (p >= tokens_.size()) return false;
        while (p < tokens_.size() && !isLineEnd(tokens_[p].type) &&
               tokens_[p].type != TokenType::Comma) {
            if (tokens_[p].type == TokenType::LParen) return false;
            if (tokens_[p].type == TokenType::Assign) return true;
            ++p;
        }
        return false;
    }

    bool isOnceStart() const {
        if (!checkIdentifier("once")) return false;
        TokenType next = peek(1).type;
        if (next == TokenType::Newline || next == TokenType::Indent) return true;
        switch (next) {
            case TokenType::Assign:
            case TokenType::ColonAssign:
            case TokenType::PlusAssign:
            case TokenType::MinusAssign:
            case TokenType::StarAssign:
            case TokenType::SlashAssign:
            case TokenType::PercentAssign:
            case TokenType::Dot:
            case TokenType::LParen:
            case TokenType::LBracket:
            case TokenType::Comma:
                return false;
            default:
                return true;
        }
    }

    std::vector<StmtPtr> parseOnce() {
        auto loc = peek().loc();
        advance();  // once
        auto s = makeStmt(StmtKind::Once, loc);
        if (!check(TokenType::Newline)) s->condition = parseExpression();
        s->onceBody = parseBlock();
        return one(std::move(s));
    }

    std::vector<StmtPtr> parseIfStatement() {
        auto loc = peek().loc();
        advance();  // if
        auto s = makeStmt(StmtKind::If, loc);
        s->condition = parseExpression();
        s->thenBody = parseBlock();

        while (checkKeyword("else")) {
            advance();
            if (checkKeyword("if")) {
                auto nested = parseIfStatement();
                for (auto& n : nested) s->elseBody.push_back(std::move(n));
                s->hasElse = true;
                break;
            }
            s->elseBody = parseBlock();
            s->hasElse = true;
            break;
        }
        return one(std::move(s));
    }

    ForSpec parseForSpec() {
        ForSpec spec;
        if (match(TokenType::LBracket)) {
            spec.isTupleLoop = true;
            while (true) {
                spec.loopVars.push_back(expectIdentifier("loop variable").text);
                if (!match(TokenType::Comma)) break;
                if (check(TokenType::RBracket)) break;
            }
            expect(TokenType::RBracket, "']'");
            if (!matchKeyword("in")) fail(peek(), "expected 'in' in tuple loop");
            spec.isForIn = true;
            spec.iterable = parseExpression();
            return spec;
        }

        auto first = expectIdentifier("loop variable").text;
        if (matchKeyword("in")) {
            spec.loopVar = first;
            spec.isForIn = true;
            spec.iterable = parseExpression();
            return spec;
        }

        expect(TokenType::Assign, "'='");
        spec.loopVar = first;
        spec.from = parseExpression();
        if (!matchKeyword("to")) fail(peek(), "expected 'to' in for loop");
        spec.to = parseExpression();
        if (matchKeyword("by")) spec.by = parseExpression();
        return spec;
    }

    std::vector<StmtPtr> parseForStatement() {
        auto loc = peek().loc();
        advance();  // for
        auto spec = parseForSpec();
        auto s = makeStmt(StmtKind::For, loc);
        s->loopVar = std::move(spec.loopVar);
        s->loopVars = std::move(spec.loopVars);
        s->isForIn = spec.isForIn;
        s->isTupleLoop = spec.isTupleLoop;
        s->from = std::move(spec.from);
        s->to = std::move(spec.to);
        s->by = std::move(spec.by);
        s->iterable = std::move(spec.iterable);
        s->body = parseBlock();
        return one(std::move(s));
    }

    std::vector<StmtPtr> parseWhileStatement() {
        auto loc = peek().loc();
        advance();  // while
        auto s = makeStmt(StmtKind::While, loc);
        s->condition = parseExpression();
        s->body = parseBlock();
        return one(std::move(s));
    }

    bool looksLikeTupleAssign() const {
        if (!check(TokenType::LBracket)) return false;
        std::size_t p = pos_ + 1;
        bool seenName = false;
        while (p < tokens_.size()) {
            if (tokens_[p].type == TokenType::Identifier) {
                seenName = true;
                ++p;
            } else if (tokens_[p].type == TokenType::Comma) {
                ++p;
            } else if (tokens_[p].type == TokenType::RBracket) {
                ++p;
                break;
            } else {
                return false;
            }
        }
        if (!seenName || p >= tokens_.size()) return false;
        return tokens_[p].type == TokenType::Assign;
    }

    std::vector<StmtPtr> parseTupleAssign() {
        auto loc = peek().loc();
        expect(TokenType::LBracket, "'['");
        std::vector<std::string> names;
        while (true) {
            names.push_back(expectIdentifier("tuple element name").text);
            if (!match(TokenType::Comma)) break;
            if (check(TokenType::RBracket)) break;
        }
        expect(TokenType::RBracket, "']'");
        expect(TokenType::Assign, "'='");
        auto value = parseExpression();

        auto s = makeStmt(StmtKind::TupleAssign, loc);
        s->tupleNames = std::move(names);
        s->value = std::move(value);
        return one(std::move(s));
    }

    std::vector<StmtPtr> parseAssignmentOrExprStatement() {
        auto loc = peek().loc();
        auto expr = parseExpression();
        if (isAssignOperator(peek().type)) {
            std::string op = advance().text;
            auto value = parseExpression();
            if (expr->kind == ExprKind::Array && op == "=") {
                bool allNames = !expr->children.empty();
                for (const auto& c : expr->children) {
                    if (!c || c->kind != ExprKind::Identifier) allNames = false;
                }
                if (allNames) {
                    auto s = makeStmt(StmtKind::TupleAssign, loc);
                    for (const auto& c : expr->children) s->tupleNames.push_back(c->text);
                    s->value = std::move(value);
                    return one(std::move(s));
                }
            }
            auto s = makeStmt(StmtKind::Assign, loc);
            s->target = std::move(expr);
            s->value = std::move(value);
            s->assignOp = std::move(op);
            return one(std::move(s));
        }

        auto s = makeStmt(StmtKind::ExprStmt, loc);
        s->expr = std::move(expr);
        return one(std::move(s));
    }

    // ---- expressions ---------------------------------------------------
    ExprPtr parseExpression() { return parseTernary(); }

    ExprPtr parseTernary() {
        auto cond = parseOr();
        if (match(TokenType::Question)) {
            auto thenExpr = parseExpression();
            expect(TokenType::Colon, "':' in conditional expression");
            auto elseExpr = parseExpression();
            auto n = makeExpr(ExprKind::Ternary, cond->loc);
            n->children.push_back(std::move(cond));
            n->children.push_back(std::move(thenExpr));
            n->children.push_back(std::move(elseExpr));
            return n;
        }
        return cond;
    }

    ExprPtr parseOr() {
        auto left = parseAnd();
        while (check(TokenType::Or) || checkKeyword("or")) {
            auto op = advance();
            auto right = parseAnd();
            auto n = makeExpr(ExprKind::Binary, op.loc());
            n->text = op.text;
            n->children.push_back(std::move(left));
            n->children.push_back(std::move(right));
            left = std::move(n);
        }
        return left;
    }

    ExprPtr parseAnd() {
        auto left = parseEquality();
        while (check(TokenType::And) || checkKeyword("and")) {
            auto op = advance();
            auto right = parseEquality();
            auto n = makeExpr(ExprKind::Binary, op.loc());
            n->text = op.text;
            n->children.push_back(std::move(left));
            n->children.push_back(std::move(right));
            left = std::move(n);
        }
        return left;
    }

    ExprPtr parseEquality() {
        auto left = parseComparison();
        while (check(TokenType::EqualEqual) || check(TokenType::NotEqual)) {
            auto op = advance();
            auto right = parseComparison();
            auto n = makeExpr(ExprKind::Binary, op.loc());
            n->text = op.text;
            n->children.push_back(std::move(left));
            n->children.push_back(std::move(right));
            left = std::move(n);
        }
        return left;
    }

    ExprPtr parseComparison() {
        auto left = parseAdditive();
        while (check(TokenType::Less) || check(TokenType::Greater) ||
               check(TokenType::LessEqual) || check(TokenType::GreaterEqual)) {
            auto op = advance();
            auto right = parseAdditive();
            auto n = makeExpr(ExprKind::Binary, op.loc());
            n->text = op.text;
            n->children.push_back(std::move(left));
            n->children.push_back(std::move(right));
            left = std::move(n);
        }
        return left;
    }

    ExprPtr parseAdditive() {
        auto left = parseMultiplicative();
        while (check(TokenType::Plus) || check(TokenType::Minus)) {
            auto op = advance();
            auto right = parseMultiplicative();
            auto n = makeExpr(ExprKind::Binary, op.loc());
            n->text = op.text;
            n->children.push_back(std::move(left));
            n->children.push_back(std::move(right));
            left = std::move(n);
        }
        return left;
    }

    ExprPtr parseMultiplicative() {
        auto left = parseUnary();
        while (check(TokenType::Star) || check(TokenType::Slash) ||
               check(TokenType::Percent)) {
            auto op = advance();
            auto right = parseUnary();
            auto n = makeExpr(ExprKind::Binary, op.loc());
            n->text = op.text;
            n->children.push_back(std::move(left));
            n->children.push_back(std::move(right));
            left = std::move(n);
        }
        return left;
    }

    ExprPtr parseUnary() {
        if (check(TokenType::Plus) || check(TokenType::Minus) || check(TokenType::Not) ||
            checkKeyword("not")) {
            auto op = advance();
            auto operand = parseUnary();
            auto n = makeExpr(ExprKind::Unary, op.loc());
            n->text = op.text;
            n->children.push_back(std::move(operand));
            return n;
        }
        return parsePostfix();
    }

    bool canParseGenericCall(std::size_t start) const {
        std::size_t p = start;
        if (p >= tokens_.size() || tokens_[p].type != TokenType::Less) return false;
        int depth = 0;
        while (p < tokens_.size()) {
            TokenType t = tokens_[p].type;
            if (t == TokenType::Less) {
                ++depth;
            } else if (t == TokenType::Greater) {
                --depth;
                ++p;
                if (depth == 0) {
                    return p < tokens_.size() && tokens_[p].type == TokenType::LParen;
                }
                continue;
            } else if (t == TokenType::Identifier || t == TokenType::Dot ||
                       t == TokenType::Comma || t == TokenType::LBracket ||
                       t == TokenType::RBracket || t == TokenType::Keyword) {
                // allowed inside a type argument list
            } else {
                return false;
            }
            ++p;
        }
        return false;
    }

    std::vector<TypeSpec> parseGenericArgs() {
        std::vector<TypeSpec> args;
        expect(TokenType::Less, "'<'");
        while (true) {
            TypeSpec spec;
            if (!tryParseTypeSpec(spec, false)) fail(peek(), "expected generic type argument");
            args.push_back(std::move(spec));
            if (!match(TokenType::Comma)) break;
        }
        expect(TokenType::Greater, "'>'");
        return args;
    }

    ExprPtr parsePostfix() {
        auto expr = parsePrimary();
        while (true) {
            if (check(TokenType::LParen)) {
                advance();
                auto call = makeExpr(ExprKind::Call, expr->loc);
                call->children.push_back(std::move(expr));
                call->args = parseCallArgs();
                expect(TokenType::RParen, "')'");
                expr = std::move(call);
                continue;
            }
            if (check(TokenType::LBracket)) {
                auto loc = peek().loc();
                advance();
                auto index = parseExpression();
                expect(TokenType::RBracket, "']'");
                auto node = makeExpr(ExprKind::Index, loc);
                node->children.push_back(std::move(expr));
                node->children.push_back(std::move(index));
                expr = std::move(node);
                continue;
            }
            if (check(TokenType::Dot)) {
                auto loc = peek().loc();
                advance();
                if (!isMemberNameToken(peek())) fail(peek(), "expected member name after '.'");
                auto name = advance().text;
                auto node = makeExpr(ExprKind::Member, loc);
                node->text = name;
                node->children.push_back(std::move(expr));
                expr = std::move(node);
                continue;
            }
            if (check(TokenType::Less) && canParseGenericCall(pos_)) {
                auto generic = parseGenericArgs();
                if (!check(TokenType::LParen)) {
                    fail(peek(), "expected call arguments after generic type arguments");
                }
                advance();
                auto call = makeExpr(ExprKind::Call, expr->loc);
                call->children.push_back(std::move(expr));
                call->genericArgs = std::move(generic);
                call->args = parseCallArgs();
                expect(TokenType::RParen, "')'");
                expr = std::move(call);
                continue;
            }
            break;
        }
        return expr;
    }

    std::vector<Arg> parseCallArgs() {
        std::vector<Arg> args;
        while (!check(TokenType::RParen) && !check(TokenType::EndOfFile)) {
            if (match(TokenType::Comma)) {
                if (check(TokenType::RParen)) break;
                continue;
            }
            Arg a;
            a.loc = peek().loc();
            if (isMemberNameToken(peek()) && peek(1).type == TokenType::Assign) {
                a.name = advance().text;
                advance();  // '='
            }
            a.value = parseExpression();
            args.push_back(std::move(a));
            if (!match(TokenType::Comma)) break;
            if (check(TokenType::RParen)) break;
        }
        return args;
    }

    ExprPtr parsePrimary() {
        const Token& t = peek();
        switch (t.type) {
            case TokenType::Number: {
                auto node = makeExpr(ExprKind::Number, t.loc());
                node->number = t.number;
                node->text = t.text;
                advance();
                return node;
            }
            case TokenType::String: {
                auto node = makeExpr(ExprKind::String, t.loc());
                node->text = t.text;
                advance();
                return node;
            }
            case TokenType::Color: {
                auto node = makeExpr(ExprKind::Color, t.loc());
                node->text = t.text;
                advance();
                return node;
            }
            case TokenType::Boolean: {
                auto node = makeExpr(ExprKind::Boolean, t.loc());
                node->boolean = (t.text == "true");
                advance();
                return node;
            }
            case TokenType::Identifier: {
                auto node = makeExpr(ExprKind::Identifier, t.loc());
                node->text = t.text;
                advance();
                return node;
            }
            case TokenType::LBracket:
                return parseArrayLiteral();
            case TokenType::LParen: {
                advance();
                auto inner = parseExpression();
                expect(TokenType::RParen, "')'");
                return inner;
            }
            case TokenType::Keyword:
                if (t.text == "if") return parseIfExpression();
                if (t.text == "for") return parseForExpression();
                if (t.text == "while") return parseWhileExpression();
                if (t.text == "switch") return parseSwitchExpression();
                if (t.text == "not") {
                    auto node = makeExpr(ExprKind::Unary, t.loc());
                    advance();
                    node->text = "not";
                    node->children.push_back(parseUnary());
                    return node;
                }
                break;
            default:
                break;
        }
        fail(t, "expected expression, found " + t.describe());
    }

    ExprPtr parseArrayLiteral() {
        auto loc = peek().loc();
        advance();  // '['
        auto node = makeExpr(ExprKind::Array, loc);
        while (!check(TokenType::RBracket) && !check(TokenType::EndOfFile)) {
            node->children.push_back(parseExpression());
            if (!match(TokenType::Comma)) break;
            if (check(TokenType::RBracket)) break;
        }
        expect(TokenType::RBracket, "']'");
        return node;
    }

    ExprPtr parseIfExpression() {
        auto loc = peek().loc();
        advance();  // if
        auto node = makeExpr(ExprKind::If, loc);
        node->condition = parseExpression();
        node->thenBody = parseBlock();
        if (checkKeyword("else")) {
            advance();
            node->hasElse = true;
            if (checkKeyword("if")) {
                auto nested = parseIfExpression();
                auto s = makeStmt(StmtKind::ExprStmt, nested->loc);
                s->expr = std::move(nested);
                node->elseBody.push_back(std::move(s));
            } else {
                node->elseBody = parseBlock();
            }
        }
        return node;
    }

    ExprPtr parseForExpression() {
        auto loc = peek().loc();
        advance();  // for
        auto spec = parseForSpec();
        auto node = makeExpr(ExprKind::For, loc);
        node->loopVar = std::move(spec.loopVar);
        node->loopVars = std::move(spec.loopVars);
        node->isForIn = spec.isForIn;
        node->isTupleLoop = spec.isTupleLoop;
        node->from = std::move(spec.from);
        node->to = std::move(spec.to);
        node->by = std::move(spec.by);
        node->iterable = std::move(spec.iterable);
        node->body = parseBlock();
        return node;
    }

    ExprPtr parseWhileExpression() {
        auto loc = peek().loc();
        advance();  // while
        auto node = makeExpr(ExprKind::While, loc);
        node->condition = parseExpression();
        node->body = parseBlock();
        return node;
    }

    ExprPtr parseSwitchExpression() {
        auto loc = peek().loc();
        advance();  // switch
        auto node = makeExpr(ExprKind::Switch, loc);
        if (!check(TokenType::Newline)) node->subject = parseExpression();

        skipNewlines();
        expect(TokenType::Indent, "INDENT");
        while (!check(TokenType::Dedent) && !check(TokenType::EndOfFile)) {
            if (match(TokenType::Newline)) continue;
            SwitchCaseAst c;
            c.loc = peek().loc();
            if (!check(TokenType::Arrow)) c.test = parseExpression();
            expect(TokenType::Arrow, "'=>'");

            if (check(TokenType::Newline)) {
                c.body = parseIndentedBlock();
                c.inlineBody = false;
            } else {
                c.body = parseInlineStatementSequence();
                c.inlineBody = true;
                if (check(TokenType::Newline)) advance();
            }
            node->cases.push_back(std::move(c));
        }
        expect(TokenType::Dedent, "DEDENT");
        blockConsumed_ = true;
        return node;
    }

    // ---- helpers -------------------------------------------------------
    static ExprPtr makeExpr(ExprKind kind, SourceLoc loc) {
        auto e = std::make_unique<Expr>();
        e->kind = kind;
        e->loc = loc;
        return e;
    }

    static StmtPtr makeStmt(StmtKind kind, SourceLoc loc) {
        auto s = std::make_unique<Stmt>();
        s->kind = kind;
        s->loc = loc;
        return s;
    }

    static std::vector<StmtPtr> one(StmtPtr s) {
        std::vector<StmtPtr> out;
        out.push_back(std::move(s));
        return out;
    }

    void registerDeclaration(Stmt& s) {
        switch (s.kind) {
            case StmtKind::FunctionDecl: {
                auto& fn = s.function;
                if (program_->functions.count(fn->name)) {
                    diagnostics_.warning("duplicate function '" + fn->name + "'", s.loc,
                                         filename_);
                }
                program_->functions[fn->name] = fn;
                break;
            }
            case StmtKind::TypeDecl: {
                auto& td = s.typeDecl;
                if (program_->types.count(td->name)) {
                    diagnostics_.warning("duplicate type '" + td->name + "'", s.loc, filename_);
                }
                program_->types[td->name] = td;
                break;
            }
            case StmtKind::EnumDecl: {
                auto& ed = s.enumDecl;
                if (program_->enums.count(ed->name)) {
                    diagnostics_.warning("duplicate enum '" + ed->name + "'", s.loc, filename_);
                }
                program_->enums[ed->name] = ed;
                break;
            }
            default:
                break;
        }
    }

    std::vector<Token> tokens_;
    std::size_t pos_ = 0;
    std::string filename_;
    int version_ = 0;
    std::string strategyAlertMessage_;
    std::shared_ptr<Program> program_;
    DiagnosticBag diagnostics_;
    bool blockConsumed_ = false;
};

}  // namespace

ParseResult Parser::parse(std::string_view source, std::string filename) const {
    LexResult lexed = pine::lex(source, filename);
    ParseResult result = parseTokens(std::move(lexed.tokens), std::move(filename), lexed.version,
                                     std::move(lexed.strategyAlertMessage));
    result.diagnostics.append(lexed.diagnostics);
    return result;
}

ParseResult Parser::parseTokens(std::vector<Token> tokens, std::string filename, int version,
                                std::string strategyAlertMessage) const {
    ParseResult result;
    result.version = version;
    result.strategyAlertMessage = std::move(strategyAlertMessage);

    if (tokens.empty() || tokens.back().type != TokenType::EndOfFile) {
        Token eof;
        eof.type = TokenType::EndOfFile;
        if (!tokens.empty()) {
            eof.line = tokens.back().line;
            eof.column = tokens.back().column;
        }
        tokens.push_back(eof);
    }

    ParserImpl impl(std::move(tokens), std::move(filename), version, result.strategyAlertMessage);
    result.program = impl.parse();
    result.diagnostics = std::move(impl.diagnostics());
    return result;
}

}  // namespace pine
