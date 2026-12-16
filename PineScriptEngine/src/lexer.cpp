#include "pine/lexer.hpp"

#include <cctype>
#include <cstdlib>
#include <string>
#include <unordered_set>
#include <utility>

namespace pine {
namespace {

const std::unordered_set<std::string>& hardKeywords() {
    static const std::unordered_set<std::string> k = {
        "if",     "else",   "for",    "while",  "switch", "break",
        "continue", "var",  "varip",  "and",    "or",     "not",
        "to",     "by",     "in",     "as",     "import", "export",
    };
    return k;
}

bool isContextualKeyword(const std::string& word) {
    return word == "type" || word == "method" || word == "enum";
}

bool isIdentStart(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

bool isIdentPart(char c) {
    return isIdentStart(c) || (c >= '0' && c <= '9');
}

bool isHex(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

std::string trim(std::string_view s) {
    std::size_t b = 0;
    while (b < s.size() && (s[b] == ' ' || s[b] == '\t')) ++b;
    std::size_t e = s.size();
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t')) --e;
    return std::string(s.substr(b, e - b));
}

void appendUtf8(std::string& out, unsigned cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

int hexValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

void captureDirective(const std::string& comment, LexResult& result) {
    // comment includes the leading "//".
    if (comment.size() < 3) return;
    std::string body = trim(std::string_view(comment).substr(2));
    if (body.rfind("@version", 0) == 0) {
        std::string rest = trim(std::string_view(body).substr(8));
        if (!rest.empty() && rest.front() == '=') rest = trim(std::string_view(rest).substr(1));
        int value = 0;
        bool any = false;
        for (char c : rest) {
            if (!std::isdigit(static_cast<unsigned char>(c))) break;
            any = true;
            value = value * 10 + (c - '0');
        }
        if (any) result.version = value;
    } else if (body.rfind("@strategy_alert_message", 0) == 0) {
        result.strategyAlertMessage = trim(std::string_view(body).substr(23));
    }
}

}  // namespace

LexResult Lexer::lex(std::string_view source, std::string filename, LexerOptions /*options*/) const {
    LexResult result;
    result.filename = std::move(filename);

    std::string src;
    src.reserve(source.size());
    std::size_t begin = 0;
    if (source.size() >= 3 && static_cast<unsigned char>(source[0]) == 0xEF &&
        static_cast<unsigned char>(source[1]) == 0xBB &&
        static_cast<unsigned char>(source[2]) == 0xBF) {
        begin = 3;  // skip a UTF-8 byte order mark
    }
    for (std::size_t k = begin; k < source.size(); ++k) {
        char c = source[k];
        if (c == '\r') {
            if (k + 1 < source.size() && source[k + 1] == '\n') continue;
            src.push_back('\n');
        } else {
            src.push_back(c);
        }
    }

    const std::size_t n = src.size();
    std::size_t i = 0;
    int line = 1;
    int col = 1;

    std::vector<int> indents{0};
    bool atLineStart = true;
    bool prevLineContinues = false;
    bool logicalHasToken = false;
    bool prevTokenWasExport = false;
    bool pendingSpace = false;
    int bracketDepth = 0;
    TokenType lastToken = TokenType::EndOfFile;

    auto emit = [&](TokenType type, std::string text, std::string raw, double number, int tokLine,
                    int tokCol, std::size_t tokOffset, bool structural) {
        Token t;
        t.type = type;
        t.text = std::move(text);
        t.raw = std::move(raw);
        t.number = number;
        t.line = tokLine;
        t.column = tokCol;
        t.offset = tokOffset;
        t.leadingSpace = structural ? false : pendingSpace;
        result.tokens.push_back(std::move(t));
        if (!structural) {
            logicalHasToken = true;
            lastToken = type;
            prevTokenWasExport =
                (type == TokenType::Keyword && result.tokens.back().text == "export");
            pendingSpace = false;
        }
    };

    auto emitStructural = [&](TokenType type, int tokLine, int tokCol) {
        Token t;
        t.type = type;
        t.line = tokLine;
        t.column = tokCol;
        t.offset = i;
        result.tokens.push_back(std::move(t));
        if (type == TokenType::Newline) {
            logicalHasToken = false;
            prevTokenWasExport = false;
        }
        pendingSpace = false;
    };

    auto addError = [&](std::string message, int errLine, int errCol) {
        result.diagnostics.error(std::move(message), SourceLoc{errLine, errCol, i},
                                 result.filename);
    };

    while (i < n) {
        if (atLineStart) {
            if (bracketDepth == 0) {
                std::size_t indentStart = i;
                int cols = 0;
                while (i < n && (src[i] == ' ' || src[i] == '\t')) {
                    if (src[i] == '\t') {
                        cols += 4;
                    } else {
                        ++cols;
                    }
                    ++i;
                    ++col;
                }

                if (i >= n) break;

                if (src[i] == '\n') {
                    ++i;
                    ++line;
                    col = 1;
                    atLineStart = true;
                    continue;
                }

                if (src[i] == '/' && i + 1 < n && src[i + 1] == '/') {
                    std::size_t eol = i;
                    while (eol < n && src[eol] != '\n') ++eol;
                    captureDirective(src.substr(i, eol - i), result);
                    if (eol < n) {
                        i = eol + 1;
                        ++line;
                        col = 1;
                    } else {
                        i = eol;
                    }
                    atLineStart = true;
                    continue;
                }

                const bool continuation = prevLineContinues || (cols % 4 != 0);
                if (!continuation) {
                    if (logicalHasToken) {
                        emitStructural(TokenType::Newline, line, 1);
                    }

                    if (cols > indents.back()) {
                        if (cols - indents.back() > 4) {
                            addError("indentation jumped more than one level", line, 1);
                        }
                        indents.push_back(cols);
                        emitStructural(TokenType::Indent, line, 1);
                    } else if (cols < indents.back()) {
                        while (indents.size() > 1 && cols < indents.back()) {
                            indents.pop_back();
                            emitStructural(TokenType::Dedent, line, 1);
                        }
                        if (indents.back() != cols) {
                            addError("inconsistent dedent", line, 1);
                            indents.push_back(cols);
                        }
                    }
                }

                pendingSpace = (i > indentStart);
                atLineStart = false;
            } else {
                atLineStart = false;
            }
        }

        if (i >= n) break;
        const char c = src[i];

        if (c == '\n') {
            if (bracketDepth == 0) {
                prevLineContinues = isContinuationToken(lastToken);
            } else {
                prevLineContinues = false;
            }
            ++i;
            ++line;
            col = 1;
            atLineStart = true;
            continue;
        }

        if (c == ' ' || c == '\t') {
            pendingSpace = true;
            ++i;
            ++col;
            continue;
        }

        if (c == '/' && i + 1 < n && src[i + 1] == '/') {
            while (i < n && src[i] != '\n') {
                ++i;
                ++col;
            }
            continue;
        }

        const int tokLine = line;
        const int tokCol = col;
        const std::size_t tokOffset = i;

        if (isIdentStart(c)) {
            std::size_t start = i;
            while (i < n && isIdentPart(src[i])) {
                ++i;
                ++col;
            }
            std::string word = src.substr(start, i - start);
            TokenType type = TokenType::Identifier;
            if (word == "true" || word == "false") {
                type = TokenType::Boolean;
            } else if (hardKeywords().count(word) != 0) {
                type = TokenType::Keyword;
            } else if (isContextualKeyword(word)) {
                // Contextual keywords are only keywords at logical line start or
                // directly after `export`, and only when followed by a name.
                bool atStart = !logicalHasToken || prevTokenWasExport;
                bool followedByName = false;
                if (atStart) {
                    std::size_t k = i;
                    while (k < n && (src[k] == ' ' || src[k] == '\t')) ++k;
                    followedByName = k < n && isIdentStart(src[k]);
                }
                if (atStart && followedByName) {
                    type = TokenType::Keyword;
                }
            }
            emit(type, word, word, 0.0, tokLine, tokCol, tokOffset, false);
            continue;
        }

        if (std::isdigit(static_cast<unsigned char>(c)) ||
            (c == '.' && i + 1 < n && std::isdigit(static_cast<unsigned char>(src[i + 1])))) {
            std::size_t start = i;
            if (src[i] == '.') {
                ++i;
                ++col;
                while (i < n && std::isdigit(static_cast<unsigned char>(src[i]))) {
                    ++i;
                    ++col;
                }
            } else {
                while (i < n && std::isdigit(static_cast<unsigned char>(src[i]))) {
                    ++i;
                    ++col;
                }
                if (i < n && src[i] == '.') {
                    ++i;
                    ++col;
                    while (i < n && std::isdigit(static_cast<unsigned char>(src[i]))) {
                        ++i;
                        ++col;
                    }
                }
            }
            if (i < n && (src[i] == 'e' || src[i] == 'E')) {
                std::size_t save = i;
                int saveCol = col;
                ++i;
                ++col;
                if (i < n && (src[i] == '+' || src[i] == '-')) {
                    ++i;
                    ++col;
                }
                if (i < n && std::isdigit(static_cast<unsigned char>(src[i]))) {
                    while (i < n && std::isdigit(static_cast<unsigned char>(src[i]))) {
                        ++i;
                        ++col;
                    }
                } else {
                    i = save;
                    col = saveCol;
                }
            }
            std::string raw = src.substr(start, i - start);
            if (i < n && isIdentPart(src[i])) {
                addError("invalid numeric literal '" + raw + "'", tokLine, tokCol);
            }
            double value = std::strtod(raw.c_str(), nullptr);
            emit(TokenType::Number, raw, raw, value, tokLine, tokCol, tokOffset, false);
            continue;
        }

        if (c == '"' || c == '\'') {
            const char quote = c;
            const bool triple = (i + 2 < n && src[i + 1] == quote && src[i + 2] == quote);
            std::size_t start = i;
            if (triple) {
                i += 3;
                col += 3;
            } else {
                ++i;
                ++col;
            }

            std::string decoded;
            bool closed = false;
            while (i < n) {
                char ch = src[i];
                if (ch == '\\') {
                    if (i + 1 >= n) {
                        ++i;
                        ++col;
                        break;
                    }
                    char esc = src[i + 1];
                    switch (esc) {
                        case 'n': decoded.push_back('\n'); break;
                        case 'r': decoded.push_back('\r'); break;
                        case 't': decoded.push_back('\t'); break;
                        case 'b': decoded.push_back('\b'); break;
                        case 'f': decoded.push_back('\f'); break;
                        case '0': decoded.push_back('\0'); break;
                        case '\\': decoded.push_back('\\'); break;
                        case '"': decoded.push_back('"'); break;
                        case '\'': decoded.push_back('\''); break;
                        case 'u': {
                            if (i + 5 < n) {
                                unsigned cp = 0;
                                bool ok = true;
                                for (int k = 0; k < 4; ++k) {
                                    int hv = hexValue(src[i + 2 + k]);
                                    if (hv < 0) {
                                        ok = false;
                                        break;
                                    }
                                    cp = cp * 16 + static_cast<unsigned>(hv);
                                }
                                if (ok) {
                                    appendUtf8(decoded, cp);
                                    i += 6;
                                    col += 6;
                                    continue;
                                }
                            }
                            decoded.push_back(esc);
                            break;
                        }
                        default:
                            decoded.push_back(esc);
                            break;
                    }
                    i += 2;
                    col += 2;
                    continue;
                }

                if (ch == '\n') {
                    if (!triple) {
                        addError("unterminated string literal", tokLine, tokCol);
                        break;
                    }
                    decoded.push_back('\n');
                    ++i;
                    ++line;
                    col = 1;
                    continue;
                }

                if (triple) {
                    if (ch == quote && i + 2 < n && src[i + 1] == quote && src[i + 2] == quote) {
                        i += 3;
                        col += 3;
                        closed = true;
                        break;
                    }
                } else if (ch == quote) {
                    ++i;
                    ++col;
                    closed = true;
                    break;
                }

                decoded.push_back(ch);
                ++i;
                ++col;
            }

            if (!closed && triple) {
                addError("unterminated triple-quoted string literal", tokLine, tokCol);
            }
            std::string raw = src.substr(start, i - start);
            emit(TokenType::String, decoded, raw, 0.0, tokLine, tokCol, tokOffset, false);
            atLineStart = false;
            continue;
        }

        if (c == '#') {
            std::size_t start = i;
            ++i;
            ++col;
            std::size_t digits = 0;
            while (i < n && isHex(src[i])) {
                ++i;
                ++col;
                ++digits;
            }
            std::string raw = src.substr(start, i - start);
            if (digits != 6 && digits != 8) {
                addError("color literal must be #RRGGBB or #RRGGBBAA", tokLine, tokCol);
            }
            if (i < n && isIdentPart(src[i])) {
                addError("invalid color literal '" + raw + "'", tokLine, tokCol);
            }
            emit(TokenType::Color, raw, raw, 0.0, tokLine, tokCol, tokOffset, false);
            continue;
        }

        auto two = [&](char a, char b) {
            return i + 1 < n && src[i] == a && src[i + 1] == b;
        };

        if (two('=', '>')) {
            i += 2;
            col += 2;
            emit(TokenType::Arrow, "=>", "=>", 0.0, tokLine, tokCol, tokOffset, false);
            continue;
        }
        if (two(':', '=')) {
            i += 2;
            col += 2;
            emit(TokenType::ColonAssign, ":=", ":=", 0.0, tokLine, tokCol, tokOffset, false);
            continue;
        }
        if (two('=', '=')) {
            i += 2;
            col += 2;
            emit(TokenType::EqualEqual, "==", "==", 0.0, tokLine, tokCol, tokOffset, false);
            continue;
        }
        if (two('!', '=')) {
            i += 2;
            col += 2;
            emit(TokenType::NotEqual, "!=", "!=", 0.0, tokLine, tokCol, tokOffset, false);
            continue;
        }
        if (two('<', '=')) {
            i += 2;
            col += 2;
            emit(TokenType::LessEqual, "<=", "<=", 0.0, tokLine, tokCol, tokOffset, false);
            continue;
        }
        if (two('>', '=')) {
            i += 2;
            col += 2;
            emit(TokenType::GreaterEqual, ">=", ">=", 0.0, tokLine, tokCol, tokOffset, false);
            continue;
        }
        if (two('+', '=')) {
            i += 2;
            col += 2;
            emit(TokenType::PlusAssign, "+=", "+=", 0.0, tokLine, tokCol, tokOffset, false);
            continue;
        }
        if (two('-', '=')) {
            i += 2;
            col += 2;
            emit(TokenType::MinusAssign, "-=", "-=", 0.0, tokLine, tokCol, tokOffset, false);
            continue;
        }
        if (two('*', '=')) {
            i += 2;
            col += 2;
            emit(TokenType::StarAssign, "*=", "*=", 0.0, tokLine, tokCol, tokOffset, false);
            continue;
        }
        if (two('/', '=')) {
            i += 2;
            col += 2;
            emit(TokenType::SlashAssign, "/=", "/=", 0.0, tokLine, tokCol, tokOffset, false);
            continue;
        }
        if (two('%', '=')) {
            i += 2;
            col += 2;
            emit(TokenType::PercentAssign, "%=", "%=", 0.0, tokLine, tokCol, tokOffset, false);
            continue;
        }
        if (two('&', '&')) {
            i += 2;
            col += 2;
            emit(TokenType::And, "&&", "&&", 0.0, tokLine, tokCol, tokOffset, false);
            continue;
        }
        if (two('|', '|')) {
            i += 2;
            col += 2;
            emit(TokenType::Or, "||", "||", 0.0, tokLine, tokCol, tokOffset, false);
            continue;
        }

        TokenType type = TokenType::EndOfFile;
        std::string text(1, c);
        switch (c) {
            case '(': type = TokenType::LParen; ++bracketDepth; break;
            case ')': type = TokenType::RParen; break;
            case '[': type = TokenType::LBracket; ++bracketDepth; break;
            case ']': type = TokenType::RBracket; break;
            case '{': type = TokenType::LBrace; ++bracketDepth; break;
            case '}': type = TokenType::RBrace; break;
            case ',': type = TokenType::Comma; break;
            case '.': type = TokenType::Dot; break;
            case ':': type = TokenType::Colon; break;
            case ';': type = TokenType::Semicolon; break;
            case '?': type = TokenType::Question; break;
            case '=': type = TokenType::Assign; break;
            case '+': type = TokenType::Plus; break;
            case '-': type = TokenType::Minus; break;
            case '*': type = TokenType::Star; break;
            case '/': type = TokenType::Slash; break;
            case '%': type = TokenType::Percent; break;
            case '<': type = TokenType::Less; break;
            case '>': type = TokenType::Greater; break;
            case '!': type = TokenType::Not; break;
            default: break;
        }

        if (type == TokenType::EndOfFile) {
            addError(std::string("unexpected character '") + c + "'", tokLine, tokCol);
            ++i;
            ++col;
            continue;
        }

        if (type == TokenType::RParen || type == TokenType::RBracket || type == TokenType::RBrace) {
            --bracketDepth;
            if (bracketDepth < 0) {
                addError("unmatched closing bracket", tokLine, tokCol);
                bracketDepth = 0;
            }
        }

        ++i;
        ++col;
        emit(type, text, text, 0.0, tokLine, tokCol, tokOffset, false);
    }

    if (bracketDepth > 0) {
        addError("unclosed bracket at end of script", line, col);
    }

    if (logicalHasToken) emitStructural(TokenType::Newline, line, col);
    while (indents.size() > 1) {
        indents.pop_back();
        emitStructural(TokenType::Dedent, line, col);
    }
    emitStructural(TokenType::EndOfFile, line, col);

    return result;
}

LexResult lex(std::string_view source, std::string filename, LexerOptions options) {
    return Lexer{}.lex(source, std::move(filename), options);
}

}  // namespace pine
