#include "pine/token.hpp"

namespace pine {

const char* tokenTypeName(TokenType type) {
    switch (type) {
        case TokenType::EndOfFile: return "EOF";
        case TokenType::Newline: return "NEWLINE";
        case TokenType::Indent: return "INDENT";
        case TokenType::Dedent: return "DEDENT";
        case TokenType::Number: return "NUMBER";
        case TokenType::String: return "STRING";
        case TokenType::Color: return "COLOR";
        case TokenType::Identifier: return "IDENTIFIER";
        case TokenType::Keyword: return "KEYWORD";
        case TokenType::Boolean: return "BOOLEAN";
        case TokenType::LParen: return "'('";
        case TokenType::RParen: return "')'";
        case TokenType::LBracket: return "'['";
        case TokenType::RBracket: return "']'";
        case TokenType::LBrace: return "'{'";
        case TokenType::RBrace: return "'}'";
        case TokenType::Comma: return "','";
        case TokenType::Dot: return "'.'";
        case TokenType::Colon: return "':'";
        case TokenType::Semicolon: return "';'";
        case TokenType::Question: return "'?'";
        case TokenType::Arrow: return "'=>'";
        case TokenType::Assign: return "'='";
        case TokenType::ColonAssign: return "':='";
        case TokenType::PlusAssign: return "'+='";
        case TokenType::MinusAssign: return "'-='";
        case TokenType::StarAssign: return "'*='";
        case TokenType::SlashAssign: return "'/='";
        case TokenType::PercentAssign: return "'%='";
        case TokenType::Plus: return "'+'";
        case TokenType::Minus: return "'-'";
        case TokenType::Star: return "'*'";
        case TokenType::Slash: return "'/'";
        case TokenType::Percent: return "'%'";
        case TokenType::EqualEqual: return "'=='";
        case TokenType::NotEqual: return "'!='";
        case TokenType::Less: return "'<'";
        case TokenType::Greater: return "'>'";
        case TokenType::LessEqual: return "'<='";
        case TokenType::GreaterEqual: return "'>='";
        case TokenType::And: return "'and'";
        case TokenType::Or: return "'or'";
        case TokenType::Not: return "'not'";
    }
    return "?";
}

bool isBinaryOperator(TokenType type) {
    switch (type) {
        case TokenType::Plus:
        case TokenType::Minus:
        case TokenType::Star:
        case TokenType::Slash:
        case TokenType::Percent:
        case TokenType::EqualEqual:
        case TokenType::NotEqual:
        case TokenType::Less:
        case TokenType::Greater:
        case TokenType::LessEqual:
        case TokenType::GreaterEqual:
        case TokenType::And:
        case TokenType::Or:
            return true;
        default:
            return false;
    }
}

bool isAssignOperator(TokenType type) {
    switch (type) {
        case TokenType::Assign:
        case TokenType::ColonAssign:
        case TokenType::PlusAssign:
        case TokenType::MinusAssign:
        case TokenType::StarAssign:
        case TokenType::SlashAssign:
        case TokenType::PercentAssign:
            return true;
        default:
            return false;
    }
}

bool isContinuationToken(TokenType type) {
    // Grammar: a line following a trailing binary/assignment/ternary operator,
    // ',', ':', 'and' or 'or' is spliced onto the previous logical line.
    switch (type) {
        case TokenType::Plus:
        case TokenType::Minus:
        case TokenType::Star:
        case TokenType::Slash:
        case TokenType::Percent:
        case TokenType::EqualEqual:
        case TokenType::NotEqual:
        case TokenType::Less:
        case TokenType::Greater:
        case TokenType::LessEqual:
        case TokenType::GreaterEqual:
        case TokenType::And:
        case TokenType::Or:
        case TokenType::Assign:
        case TokenType::ColonAssign:
        case TokenType::PlusAssign:
        case TokenType::MinusAssign:
        case TokenType::StarAssign:
        case TokenType::SlashAssign:
        case TokenType::PercentAssign:
        case TokenType::Comma:
        case TokenType::Colon:
        case TokenType::Question:
            return true;
        default:
            return false;
    }
}

std::string Token::describe() const {
    std::string out = tokenTypeName(type);
    if (!text.empty() && type != TokenType::Newline && type != TokenType::Indent &&
        type != TokenType::Dedent && type != TokenType::EndOfFile) {
        out += " '";
        out += text;
        out += "'";
    }
    return out;
}

}  // namespace pine
