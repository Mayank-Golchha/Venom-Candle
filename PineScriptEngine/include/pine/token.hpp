#pragma once

#include <string>
#include <string_view>

#include "pine/diagnostics.hpp"

namespace pine {

enum class TokenType {
    EndOfFile,
    Newline,
    Indent,
    Dedent,

    Number,
    String,
    Color,
    Identifier,
    Keyword,
    Boolean,

    LParen,
    RParen,
    LBracket,
    RBracket,
    LBrace,
    RBrace,
    Comma,
    Dot,
    Colon,
    Semicolon,
    Question,
    Arrow,

    Assign,
    ColonAssign,
    PlusAssign,
    MinusAssign,
    StarAssign,
    SlashAssign,
    PercentAssign,

    Plus,
    Minus,
    Star,
    Slash,
    Percent,

    EqualEqual,
    NotEqual,
    Less,
    Greater,
    LessEqual,
    GreaterEqual,

    And,
    Or,
    Not,
};

[[nodiscard]] const char* tokenTypeName(TokenType type);
[[nodiscard]] bool isBinaryOperator(TokenType type);
[[nodiscard]] bool isAssignOperator(TokenType type);
[[nodiscard]] bool isContinuationToken(TokenType type);

struct Token {
    TokenType type = TokenType::EndOfFile;
    std::string text;  // decoded text for strings/colors, lexeme for everything else
    std::string raw;   // exact source spelling
    double number = 0.0;
    int line = 1;
    int column = 1;
    std::size_t offset = 0;
    bool leadingSpace = false;

    [[nodiscard]] bool is(TokenType t) const { return type == t; }
    [[nodiscard]] bool isKeyword(std::string_view word) const {
        return type == TokenType::Keyword && text == word;
    }
    [[nodiscard]] bool isIdentifier(std::string_view word) const {
        return type == TokenType::Identifier && text == word;
    }
    [[nodiscard]] bool isWord(std::string_view word) const {
        return (type == TokenType::Identifier || type == TokenType::Keyword) && text == word;
    }
    [[nodiscard]] SourceLoc loc() const { return SourceLoc{line, column, offset}; }
    [[nodiscard]] std::string describe() const;
};

}  // namespace pine
