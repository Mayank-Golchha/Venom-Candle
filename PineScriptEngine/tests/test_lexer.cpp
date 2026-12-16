#include "test_framework.hpp"

#include <string>
#include <vector>

#include "pine/lexer.hpp"

using pine::LexResult;
using pine::Token;
using pine::TokenType;

namespace {

std::string tokenDump(const LexResult& result) {
    std::string out;
    for (const auto& t : result.tokens) {
        if (!out.empty()) out += " ";
        out += pine::tokenTypeName(t.type);
        if (!t.text.empty() && t.type != TokenType::Newline && t.type != TokenType::Indent &&
            t.type != TokenType::Dedent && t.type != TokenType::EndOfFile) {
            out += "(";
            out += t.text;
            out += ")";
        }
    }
    return out;
}

std::vector<TokenType> types(const LexResult& result) {
    std::vector<TokenType> out;
    for (const auto& t : result.tokens) out.push_back(t.type);
    return out;
}

const Token* first(const LexResult& result, TokenType type) {
    for (const auto& t : result.tokens) {
        if (t.type == type) return &t;
    }
    return nullptr;
}

}  // namespace

PINE_TEST(Lexer, Numbers) {
    auto r = pine::lex("a = 1\nb = .5\nc = 0.\nd = 1.25e-3\ne = 2E+4\n");
    if (r.diagnostics.hasErrors()) {
        std::cerr << tokenDump(r) << "\n";
        r.diagnostics.print(std::cerr);
    }
    CHECK(!r.diagnostics.hasErrors());
    const auto& toks = r.tokens;
    std::vector<double> nums;
    for (const auto& t : toks) {
        if (t.type == TokenType::Number) nums.push_back(t.number);
    }
    CHECK_EQ(nums.size(), 5u);
    CHECK_NEAR(nums[0], 1.0, 1e-12);
    CHECK_NEAR(nums[1], 0.5, 1e-12);
    CHECK_NEAR(nums[2], 0.0, 1e-12);
    CHECK_NEAR(nums[3], 0.00125, 1e-12);
    CHECK_NEAR(nums[4], 20000.0, 1e-12);
}

PINE_TEST(Lexer, StringsAndEscapes) {
    auto r = pine::lex(
        "a = \"hello\\nworld\"\n"
        "b = 'single'\n"
        "c = \"\"\"line one\nline two\"\"\"\n"
        "d = '''triple\nsingle'''\n");
    CHECK(!r.diagnostics.hasErrors());
    std::vector<std::string> strings;
    for (const auto& t : r.tokens) {
        if (t.type == TokenType::String) strings.push_back(t.text);
    }
    CHECK_EQ(strings.size(), 4u);
    CHECK_EQ(strings[0], std::string("hello\nworld"));
    CHECK_EQ(strings[1], std::string("single"));
    CHECK_EQ(strings[2], std::string("line one\nline two"));
    CHECK_EQ(strings[3], std::string("triple\nsingle"));
}

PINE_TEST(Lexer, ColorLiterals) {
    auto r = pine::lex("c1 = #FF8800\nc2 = #ff880080\n");
    CHECK(!r.diagnostics.hasErrors());
    std::vector<std::string> colors;
    for (const auto& t : r.tokens) {
        if (t.type == TokenType::Color) colors.push_back(t.text);
    }
    CHECK_EQ(colors.size(), 2u);
    if (colors.size() == 2) {
        CHECK_EQ(colors[0], std::string("#FF8800"));
        CHECK_EQ(colors[1], std::string("#ff880080"));
    }
}

PINE_TEST(Lexer, ColorLiteralRejectsBadLength) {
    auto r = pine::lex("c = #FFF\n");
    CHECK(r.diagnostics.hasErrors());
}

PINE_TEST(Lexer, Indentation) {
    auto r = pine::lex(
        "if true\n"
        "    a = 1\n"
        "    if a\n"
        "        b = 2\n"
        "    c = 3\n"
        "d = 4\n");
    CHECK(!r.diagnostics.hasErrors());
    auto t = types(r);
    int indents = 0;
    int dedents = 0;
    for (auto x : t) {
        if (x == TokenType::Indent) ++indents;
        if (x == TokenType::Dedent) ++dedents;
    }
    CHECK_EQ(indents, 2);
    CHECK_EQ(dedents, 2);
}

PINE_TEST(Lexer, TabIsFourColumns) {
    auto r = pine::lex("if true\n\ta = 1\n\tb = 2\n");
    CHECK(!r.diagnostics.hasErrors());
    CHECK_EQ(first(r, TokenType::Indent) != nullptr, true);
}

PINE_TEST(Lexer, IndentJumpIsError) {
    auto r = pine::lex("if true\n        a = 1\n");
    CHECK(r.diagnostics.hasErrors());
}

PINE_TEST(Lexer, WrappedContinuationOperator) {
    auto r = pine::lex("x = 1 +\n    2\n");
    CHECK(!r.diagnostics.hasErrors());
    int newlines = 0;
    for (const auto& t : r.tokens) {
        if (t.type == TokenType::Newline) ++newlines;
    }
    // One NEWLINE at end of the logical line, one before EOF is not emitted twice.
    CHECK_EQ(newlines, 1);
    CHECK_EQ(r.tokens.size(), 7u);  // x = 1 + 2 NEWLINE EOF
}

PINE_TEST(Lexer, NonMultipleIndentWraps) {
    auto r = pine::lex("x = 1\n   + 2\n");
    CHECK(!r.diagnostics.hasErrors());
    int newlines = 0;
    for (const auto& t : r.tokens) {
        if (t.type == TokenType::Newline) ++newlines;
    }
    CHECK_EQ(newlines, 1);
}

PINE_TEST(Lexer, TrailingCommaWraps) {
    auto r = pine::lex("x = 1,\n    y = 2\n");
    CHECK(!r.diagnostics.hasErrors());
    int newlines = 0;
    for (const auto& t : r.tokens) {
        if (t.type == TokenType::Newline) ++newlines;
    }
    CHECK_EQ(newlines, 1);
}

PINE_TEST(Lexer, BracketsSuppressNewlines) {
    auto r = pine::lex("x = array.new<float>(\n    1,\n    2\n)\n");
    CHECK(!r.diagnostics.hasErrors());
    int newlines = 0;
    for (const auto& t : r.tokens) {
        if (t.type == TokenType::Newline) ++newlines;
    }
    CHECK_EQ(newlines, 1);
}

PINE_TEST(Lexer, ContextualKeywords) {
    auto r = pine::lex("type Foo\n    int x\nf = type\nx = method + enum\n");
    CHECK(!r.diagnostics.hasErrors());
    int typeKeywords = 0;
    int methodKeywords = 0;
    int enumKeywords = 0;
    for (const auto& t : r.tokens) {
        if (t.type == TokenType::Keyword && t.text == "type") ++typeKeywords;
        if (t.type == TokenType::Keyword && t.text == "method") ++methodKeywords;
        if (t.type == TokenType::Keyword && t.text == "enum") ++enumKeywords;
    }
    CHECK_EQ(typeKeywords, 1);
    CHECK_EQ(methodKeywords, 0);
    CHECK_EQ(enumKeywords, 0);
}

PINE_TEST(Lexer, ExportContextualKeyword) {
    auto r = pine::lex("export type Foo\n    int x\n");
    int typeKeywords = 0;
    for (const auto& t : r.tokens) {
        if (t.type == TokenType::Keyword && t.text == "type") ++typeKeywords;
    }
    CHECK_EQ(typeKeywords, 1);
}

PINE_TEST(Lexer, CommentsAreDropped) {
    auto r = pine::lex("// leading\nx = 1 // trailing\ny = 2\n");
    CHECK(!r.diagnostics.hasErrors());
    std::size_t identifiers = 0;
    for (const auto& t : r.tokens) {
        if (t.type == TokenType::Identifier) ++identifiers;
    }
    CHECK_EQ(identifiers, 2u);
}

PINE_TEST(Lexer, VersionDirective) {
    auto r = pine::lex("//@version=6\nx = 1\n");
    CHECK_EQ(r.version, 6);
    CHECK(!r.diagnostics.hasErrors());
}

PINE_TEST(Lexer, OperatorsLongestMatch) {
    auto r = pine::lex("x := 1\ny += 2\nz = a <= b and c != d or e >= f\n");
    CHECK(!r.diagnostics.hasErrors());
    bool colonAssign = false;
    bool plusAssign = false;
    bool lte = false;
    bool neq = false;
    bool gte = false;
    for (const auto& t : r.tokens) {
        if (t.type == TokenType::ColonAssign) colonAssign = true;
        if (t.type == TokenType::PlusAssign) plusAssign = true;
        if (t.type == TokenType::LessEqual) lte = true;
        if (t.type == TokenType::NotEqual) neq = true;
        if (t.type == TokenType::GreaterEqual) gte = true;
    }
    CHECK(colonAssign);
    CHECK(plusAssign);
    CHECK(lte);
    CHECK(neq);
    CHECK(gte);
}

PINE_TEST(Lexer, ErrorUnterminatedString) {
    auto r = pine::lex("x = \"abc\n");
    CHECK(r.diagnostics.hasErrors());
}

PINE_TEST(Lexer, SkipsUtf8Bom) {
    auto r = pine::lex("\xEF\xBB\xBF//@version=6\nx = 1\n");
    CHECK(!r.diagnostics.hasErrors());
    CHECK_EQ(r.version, 6);
    std::size_t identifiers = 0;
    for (const auto& t : r.tokens) {
        if (t.type == TokenType::Identifier) ++identifiers;
    }
    CHECK_EQ(identifiers, 1u);
}
