#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "pine/diagnostics.hpp"
#include "pine/token.hpp"

namespace pine {

struct LexerOptions {};

struct LexResult {
    std::vector<Token> tokens;
    DiagnosticBag diagnostics;
    int version = 0;
    std::string strategyAlertMessage;
    std::string filename;
};

// Tokenizes Pine Script source and inserts NEWLINE / INDENT / DEDENT tokens.
//
// Indentation rules:
//   * one tab is four columns
//   * a new logical line at a column that is a multiple of four adjusts the
//     indentation stack (INDENT/DEDENT)
//   * a non-multiple-of-four column, or a line following a trailing operator,
//     comma, colon, "and" or "or" is treated as a wrapped continuation
//   * newlines and comments are suppressed while inside (), [] or {}
class Lexer {
public:
    LexResult lex(std::string_view source, std::string filename = "<script>",
                  LexerOptions options = {}) const;
};

[[nodiscard]] LexResult lex(std::string_view source, std::string filename = "<script>",
                            LexerOptions options = {});

}  // namespace pine
