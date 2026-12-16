#include "venom/scanner/expression.h"

#include "internal/expression_impl.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>

namespace vc::scanner {
namespace {

std::string lower(std::string_view text)
{
    std::string out(text);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

enum class Tok : std::uint8_t {
    End = 0, Number, Ident, String, LParen, RParen, Comma, Dot, LBracket, RBracket,
    Plus, Minus, Star, Slash, Percent, Caret, Gt, Ge, Lt, Le, Eq, Ne, Question,
    Colon, And, Or, Not, CrossAbove, CrossBelow, Between, In
};

struct Token {
    Tok type = Tok::End;
    std::string text;
    double number = 0.0;
    std::size_t position = 0;
};

class Lexer {
public:
    explicit Lexer(std::string_view text) : m_text(text) {}

    Result<std::vector<Token>> run()
    {
        std::vector<Token> tokens;
        for (;;) {
            Token token = next();
            if (token.type == Tok::End) {
                tokens.push_back(token);
                return tokens;
            }
            tokens.push_back(std::move(token));
        }
    }

private:
    void skip()
    {
        while (m_pos < m_text.size()) {
            const char c = m_text[m_pos];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                ++m_pos;
            } else if (c == '#') {
                while (m_pos < m_text.size() && m_text[m_pos] != '\n') ++m_pos;
            } else if (c == '/' && m_pos + 1 < m_text.size() && m_text[m_pos + 1] == '/') {
                while (m_pos < m_text.size() && m_text[m_pos] != '\n') ++m_pos;
            } else {
                break;
            }
        }
    }

    Token make(Tok type, std::size_t position, std::string text = {})
    {
        Token token;
        token.type = type;
        token.position = position;
        token.text = std::move(text);
        return token;
    }

    Token next()
    {
        skip();
        const std::size_t start = m_pos;
        if (m_pos >= m_text.size()) return make(Tok::End, start);
        const char c = m_text[m_pos++];

        if (std::isdigit(static_cast<unsigned char>(c)) ||
            (c == '.' && m_pos < m_text.size() && std::isdigit(static_cast<unsigned char>(m_text[m_pos])))) {
            while (m_pos < m_text.size() && std::isdigit(static_cast<unsigned char>(m_text[m_pos]))) ++m_pos;
            if (m_pos < m_text.size() && m_text[m_pos] == '.') {
                ++m_pos;
                while (m_pos < m_text.size() && std::isdigit(static_cast<unsigned char>(m_text[m_pos]))) ++m_pos;
            }
            if (m_pos < m_text.size() && (m_text[m_pos] == 'e' || m_text[m_pos] == 'E')) {
                ++m_pos;
                if (m_pos < m_text.size() && (m_text[m_pos] == '+' || m_text[m_pos] == '-')) ++m_pos;
                while (m_pos < m_text.size() && std::isdigit(static_cast<unsigned char>(m_text[m_pos]))) ++m_pos;
            }
            Token token = make(Tok::Number, start, std::string(m_text.substr(start, m_pos - start)));
            token.number = std::strtod(token.text.c_str(), nullptr);
            return token;
        }

        if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
            while (m_pos < m_text.size() &&
                   (std::isalnum(static_cast<unsigned char>(m_text[m_pos])) || m_text[m_pos] == '_')) {
                ++m_pos;
            }
            std::string word(m_text.substr(start, m_pos - start));
            const std::string key = lower(word);
            if (key == "and") return make(Tok::And, start, word);
            if (key == "or") return make(Tok::Or, start, word);
            if (key == "not") return make(Tok::Not, start, word);
            if (key == "crosses_above" || key == "cross_above") return make(Tok::CrossAbove, start, word);
            if (key == "crosses_below" || key == "cross_below") return make(Tok::CrossBelow, start, word);
            if (key == "between") return make(Tok::Between, start, word);
            if (key == "in") return make(Tok::In, start, word);
            return make(Tok::Ident, start, std::move(word));
        }

        if (c == '"' || c == '\'') {
            const char quote = c;
            std::string value;
            while (m_pos < m_text.size() && m_text[m_pos] != quote) {
                if (m_text[m_pos] == '\\' && m_pos + 1 < m_text.size()) {
                    ++m_pos;
                    value.push_back(m_text[m_pos++]);
                } else {
                    value.push_back(m_text[m_pos++]);
                }
            }
            if (m_pos >= m_text.size()) return make(Tok::End, start);
            ++m_pos;
            return make(Tok::String, start, std::move(value));
        }

        switch (c) {
        case '(': return make(Tok::LParen, start);
        case ')': return make(Tok::RParen, start);
        case ',': return make(Tok::Comma, start);
        case '.': return make(Tok::Dot, start);
        case '[': return make(Tok::LBracket, start);
        case ']': return make(Tok::RBracket, start);
        case '+': return make(Tok::Plus, start);
        case '-': return make(Tok::Minus, start);
        case '/': return make(Tok::Slash, start);
        case '%': return make(Tok::Percent, start);
        case '?': return make(Tok::Question, start);
        case ':': return make(Tok::Colon, start);
        case '*':
            if (m_pos < m_text.size() && m_text[m_pos] == '*') {
                ++m_pos;
                return make(Tok::Caret, start);
            }
            return make(Tok::Star, start);
        case '^': return make(Tok::Caret, start);
        case '>':
            if (m_pos < m_text.size() && m_text[m_pos] == '=') { ++m_pos; return make(Tok::Ge, start); }
            return make(Tok::Gt, start);
        case '<':
            if (m_pos < m_text.size() && m_text[m_pos] == '=') { ++m_pos; return make(Tok::Le, start); }
            return make(Tok::Lt, start);
        case '=':
            if (m_pos < m_text.size() && m_text[m_pos] == '=') ++m_pos;
            return make(Tok::Eq, start);
        case '!':
            if (m_pos < m_text.size() && m_text[m_pos] == '=') { ++m_pos; return make(Tok::Ne, start); }
            return make(Tok::Not, start);
        case '&':
            if (m_pos < m_text.size() && m_text[m_pos] == '&') { ++m_pos; return make(Tok::And, start); }
            return make(Tok::And, start);
        case '|':
            if (m_pos < m_text.size() && m_text[m_pos] == '|') { ++m_pos; return make(Tok::Or, start); }
            return make(Tok::Or, start);
        default:
            return make(Tok::End, start);
        }
    }

    std::string_view m_text;
    std::size_t m_pos = 0;
};

enum class NodeKind : std::uint8_t {
    Number = 0, String, Bool, Null, Field, Fundamental, Option, Constant,
    Unary, Binary, Call, Ternary, Index
};

enum class UnOp : std::uint8_t { Neg = 0, Not };
enum class BinOp : std::uint8_t {
    Add = 0, Sub, Mul, Div, Mod, Pow, Gt, Ge, Lt, Le, Eq, Ne, And, Or,
    CrossAbove, CrossBelow
};

struct Node {
    NodeKind kind = NodeKind::Number;
    double number = 0.0;
    std::string text;
    UnOp unary = UnOp::Neg;
    BinOp binary = BinOp::Add;
    MarketField field = MarketField::Close;
    OptionField option = OptionField::Strike;
    Timeframe timeframe = Timeframe::Day1;
    bool timeframeExplicit = false;
    std::vector<std::unique_ptr<Node>> args;
};

std::unique_ptr<Node> makeNode(NodeKind kind)
{
    auto node = std::make_unique<Node>();
    node->kind = kind;
    return node;
}

class Parser {
public:
    explicit Parser(std::vector<Token> tokens) : m_tokens(std::move(tokens)) {}

    std::unique_ptr<Node> parse()
    {
        auto node = parseTernary();
        if (!node) return nullptr;
        if (!check(Tok::End)) {
            fail("unexpected token after expression");
            return nullptr;
        }
        return node;
    }

    [[nodiscard]] const std::string& error() const noexcept { return m_error; }

private:
    [[nodiscard]] const Token& current() const { return m_tokens[m_pos]; }
    [[nodiscard]] const Token& peek(std::size_t ahead = 1) const
    {
        const std::size_t index = m_pos + ahead;
        return index < m_tokens.size() ? m_tokens[index] : m_tokens.back();
    }
    [[nodiscard]] bool check(Tok type) const { return current().type == type; }
    bool match(Tok type)
    {
        if (!check(type)) return false;
        ++m_pos;
        return true;
    }
    bool expect(Tok type, std::string_view what)
    {
        if (match(type)) return true;
        fail(std::string("expected ") + std::string(what));
        return false;
    }
    void fail(std::string message)
    {
        if (m_error.empty()) {
            m_error = std::move(message) + " at byte " + std::to_string(current().position);
        }
    }

    std::unique_ptr<Node> parseTernary()
    {
        auto condition = parseOr();
        if (!condition) return nullptr;
        if (!match(Tok::Question)) return condition;
        auto whenTrue = parseTernary();
        if (!whenTrue) return nullptr;
        if (!expect(Tok::Colon, "':'")) return nullptr;
        auto whenFalse = parseTernary();
        if (!whenFalse) return nullptr;
        auto node = makeNode(NodeKind::Ternary);
        node->args.push_back(std::move(condition));
        node->args.push_back(std::move(whenTrue));
        node->args.push_back(std::move(whenFalse));
        return node;
    }

    std::unique_ptr<Node> parseOr()
    {
        auto left = parseAnd();
        if (!left) return nullptr;
        while (match(Tok::Or)) {
            auto right = parseAnd();
            if (!right) return nullptr;
            auto node = makeNode(NodeKind::Binary);
            node->binary = BinOp::Or;
            node->args.push_back(std::move(left));
            node->args.push_back(std::move(right));
            left = std::move(node);
        }
        return left;
    }

    std::unique_ptr<Node> parseAnd()
    {
        auto left = parseNot();
        if (!left) return nullptr;
        while (match(Tok::And)) {
            auto right = parseNot();
            if (!right) return nullptr;
            auto node = makeNode(NodeKind::Binary);
            node->binary = BinOp::And;
            node->args.push_back(std::move(left));
            node->args.push_back(std::move(right));
            left = std::move(node);
        }
        return left;
    }

    std::unique_ptr<Node> parseNot()
    {
        if (match(Tok::Not)) {
            auto child = parseNot();
            if (!child) return nullptr;
            auto node = makeNode(NodeKind::Unary);
            node->unary = UnOp::Not;
            node->args.push_back(std::move(child));
            return node;
        }
        return parseComparison();
    }

    std::unique_ptr<Node> parseComparison()
    {
        auto left = parseAdd();
        if (!left) return nullptr;
        for (;;) {
            BinOp op;
            bool isComparison = true;
            switch (current().type) {
            case Tok::Gt: op = BinOp::Gt; break;
            case Tok::Ge: op = BinOp::Ge; break;
            case Tok::Lt: op = BinOp::Lt; break;
            case Tok::Le: op = BinOp::Le; break;
            case Tok::Eq: op = BinOp::Eq; break;
            case Tok::Ne: op = BinOp::Ne; break;
            case Tok::CrossAbove: op = BinOp::CrossAbove; break;
            case Tok::CrossBelow: op = BinOp::CrossBelow; break;
            case Tok::Between: {
                ++m_pos;
                auto low = parseAdd();
                if (!low) return nullptr;
                if (!expect(Tok::And, "'and' in between expression")) return nullptr;
                auto high = parseAdd();
                if (!high) return nullptr;
                auto node = makeNode(NodeKind::Call);
                node->text = "between";
                node->args.push_back(std::move(left));
                node->args.push_back(std::move(low));
                node->args.push_back(std::move(high));
                return node;
            }
            default:
                isComparison = false;
                break;
            }
            if (!isComparison) break;
            ++m_pos;
            auto right = parseAdd();
            if (!right) return nullptr;
            auto node = makeNode(NodeKind::Binary);
            node->binary = op;
            node->args.push_back(std::move(left));
            node->args.push_back(std::move(right));
            left = std::move(node);
        }
        return left;
    }

    std::unique_ptr<Node> parseAdd()
    {
        auto left = parseMul();
        if (!left) return nullptr;
        while (check(Tok::Plus) || check(Tok::Minus)) {
            const BinOp op = check(Tok::Plus) ? BinOp::Add : BinOp::Sub;
            ++m_pos;
            auto right = parseMul();
            if (!right) return nullptr;
            auto node = makeNode(NodeKind::Binary);
            node->binary = op;
            node->args.push_back(std::move(left));
            node->args.push_back(std::move(right));
            left = std::move(node);
        }
        return left;
    }

    std::unique_ptr<Node> parseMul()
    {
        auto left = parseUnary();
        if (!left) return nullptr;
        while (check(Tok::Star) || check(Tok::Slash) || check(Tok::Percent)) {
            BinOp op = BinOp::Mul;
            if (check(Tok::Slash)) op = BinOp::Div;
            else if (check(Tok::Percent)) op = BinOp::Mod;
            ++m_pos;
            auto right = parseUnary();
            if (!right) return nullptr;
            auto node = makeNode(NodeKind::Binary);
            node->binary = op;
            node->args.push_back(std::move(left));
            node->args.push_back(std::move(right));
            left = std::move(node);
        }
        return left;
    }

    std::unique_ptr<Node> parseUnary()
    {
        if (match(Tok::Minus)) {
            auto child = parseUnary();
            if (!child) return nullptr;
            auto node = makeNode(NodeKind::Unary);
            node->unary = UnOp::Neg;
            node->args.push_back(std::move(child));
            return node;
        }
        if (match(Tok::Plus)) return parseUnary();
        return parsePower();
    }

    std::unique_ptr<Node> parsePower()
    {
        auto left = parsePostfix();
        if (!left) return nullptr;
        if (match(Tok::Caret)) {
            auto right = parsePower();
            if (!right) return nullptr;
            auto node = makeNode(NodeKind::Binary);
            node->binary = BinOp::Pow;
            node->args.push_back(std::move(left));
            node->args.push_back(std::move(right));
            return node;
        }
        return left;
    }

    std::unique_ptr<Node> parsePostfix()
    {
        auto node = parsePrimary();
        if (!node) return nullptr;
        while (match(Tok::LBracket)) {
            if (!check(Tok::Number)) {
                fail("bar offset must be an integer literal");
                return nullptr;
            }
            const double offset = current().number;
            ++m_pos;
            if (offset < 0.0 || std::floor(offset) != offset) {
                fail("bar offset must be a non-negative integer");
                return nullptr;
            }
            if (!expect(Tok::RBracket, "']'")) return nullptr;
            auto index = makeNode(NodeKind::Index);
            index->number = offset;
            index->args.push_back(std::move(node));
            node = std::move(index);
        }
        return node;
    }

    std::unique_ptr<Node> parsePrimary()
    {
        if (match(Tok::Number)) {
            auto node = makeNode(NodeKind::Number);
            node->number = m_tokens[m_pos - 1].number;
            return node;
        }
        if (match(Tok::String)) {
            auto node = makeNode(NodeKind::String);
            node->text = m_tokens[m_pos - 1].text;
            return node;
        }
        if (match(Tok::LParen)) {
            auto node = parseTernary();
            if (!node) return nullptr;
            if (!expect(Tok::RParen, "')'")) return nullptr;
            return node;
        }
        if (!check(Tok::Ident)) {
            fail("expected an expression");
            return nullptr;
        }

        const std::string name = current().text;
        const std::string key = lower(name);
        ++m_pos;
        if (key == "true" || key == "false") {
            auto node = makeNode(NodeKind::Bool);
            node->number = key == "true" ? 1.0 : 0.0;
            return node;
        }
        if (key == "null" || key == "nan") {
            return makeNode(NodeKind::Null);
        }

        Timeframe timeframe = Timeframe::Day1;
        bool explicitTimeframe = false;
        if (key == "u" && match(Tok::Dot)) {
            if (check(Tok::Ident) && isTimeframeName(current().text)) {
                timeframe = timeframeFromName(current().text);
                explicitTimeframe = true;
                ++m_pos;
                if (!expect(Tok::Dot, "'.' after timeframe")) return nullptr;
            }
            if (!check(Tok::Ident)) {
                fail("expected a field or indicator after 'U.'");
                return nullptr;
            }
            const std::string member = current().text;
            ++m_pos;
            if (match(Tok::LParen)) {
                auto node = parseCall(lower(member), timeframe, explicitTimeframe);
                return node;
            }
            return makeField(lower(member), timeframe, explicitTimeframe);
        }

        if (match(Tok::LParen)) {
            return parseCall(key, timeframe, explicitTimeframe);
        }
        return makeField(key, timeframe, explicitTimeframe);
    }

    std::unique_ptr<Node> parseCall(std::string name, Timeframe timeframe, bool explicitTimeframe)
    {
        auto node = makeNode(NodeKind::Call);
        node->text = std::move(name);
        node->timeframe = timeframe;
        node->timeframeExplicit = explicitTimeframe;
        if (match(Tok::RParen)) return node;
        for (;;) {
            auto arg = parseTernary();
            if (!arg) return nullptr;
            node->args.push_back(std::move(arg));
            if (match(Tok::Comma)) continue;
            if (match(Tok::RParen)) break;
            fail("expected ',' or ')' in function call");
            return nullptr;
        }
        return node;
    }

    std::unique_ptr<Node> makeField(std::string name, Timeframe timeframe, bool explicitTimeframe)
    {
        auto node = makeNode(NodeKind::Field);
        node->text = std::move(name);
        node->timeframe = timeframe;
        node->timeframeExplicit = explicitTimeframe;
        return node;
    }

    std::vector<Token> m_tokens;
    std::size_t m_pos = 0;
    std::string m_error;
};

// ---------------------------------------------------------------------------
// Name tables
// ---------------------------------------------------------------------------

struct FieldName {
    std::string_view name;
    MarketField field;
};

constexpr FieldName kMarketFields[] = {
    {"last", MarketField::Last}, {"ltp", MarketField::Last}, {"price", MarketField::Last},
    {"open", MarketField::Open}, {"high", MarketField::High}, {"low", MarketField::Low},
    {"close", MarketField::Close}, {"prev_close", MarketField::PrevClose},
    {"change", MarketField::Change}, {"change_pct", MarketField::ChangePct},
    {"volume", MarketField::Volume}, {"turnover", MarketField::Turnover},
    {"vwap", MarketField::Vwap}, {"avg_price", MarketField::AvgPrice},
    {"bid", MarketField::Bid}, {"ask", MarketField::Ask},
    {"bid_qty", MarketField::BidQty}, {"ask_qty", MarketField::AskQty},
    {"last_qty", MarketField::LastQty}, {"spread", MarketField::Spread},
    {"spread_pct", MarketField::SpreadPct}, {"microprice", MarketField::Microprice},
    {"oi", MarketField::OpenInterest}, {"open_interest", MarketField::OpenInterest},
    {"prev_oi", MarketField::PrevOpenInterest}, {"oi_change_pct", MarketField::OiChangePct},
    {"day_high", MarketField::DayHigh}, {"day_low", MarketField::DayLow},
    {"prev_day_high", MarketField::PrevDayHigh}, {"prev_day_low", MarketField::PrevDayLow},
    {"gap_pct", MarketField::GapPct}, {"gap_up", MarketField::GapUp},
    {"gap_down", MarketField::GapDown}, {"upper_circuit", MarketField::UpperCircuit},
    {"lower_circuit", MarketField::LowerCircuit}, {"settlement_price", MarketField::SettlementPrice},
    {"timestamp", MarketField::Timestamp}, {"relative_volume", MarketField::RelativeVolume},
    {"volume_surge", MarketField::VolumeSurge}, {"consecutive_bull", MarketField::ConsecutiveBull},
    {"consecutive_bear", MarketField::ConsecutiveBear}, {"large_candle", MarketField::LargeCandle},
    {"new_intraday_high", MarketField::NewIntradayHigh},
    {"new_intraday_low", MarketField::NewIntradayLow},
    {"price_velocity", MarketField::PriceVelocity}, {"tick_momentum", MarketField::TickMomentum},
    {"short_term_volatility", MarketField::ShortTermVolatility},
    {"trade_imbalance", MarketField::TradeImbalance}, {"cum_delta", MarketField::CumDelta},
    {"large_trade_ratio", MarketField::LargeTradeRatio},
    {"bid_ask_imbalance", MarketField::BidAskImbalance},
    {"depth_imbalance", MarketField::DepthImbalance},
    {"spread_widening", MarketField::SpreadWidening},
    {"liquidity_disappearance", MarketField::LiquidityDisappearance},
    {"trade_frequency", MarketField::TradeFrequency}, {"avg_trade_size", MarketField::AvgTradeSize},
    {"day_range_pct", MarketField::DayRangePct},
    {"dist_from_day_high_pct", MarketField::DistFromDayHighPct},
    {"dist_from_day_low_pct", MarketField::DistFromDayLowPct},
    {"dist_from_vwap_pct", MarketField::DistFromVwapPct},
    {"dist_from_vwap_std", MarketField::DistFromVwapStd},
    {"vwap_cross_above", MarketField::VwapCrossAbove},
    {"vwap_cross_below", MarketField::VwapCrossBelow},
    {"higher_high", MarketField::HigherHigh}, {"higher_low", MarketField::HigherLow},
    {"lower_high", MarketField::LowerHigh}, {"lower_low", MarketField::LowerLow},
    {"is_option", MarketField::IsOption}, {"is_future", MarketField::IsFuture}
};

struct OptionName {
    std::string_view name;
    OptionField field;
};

constexpr OptionName kOptionFields[] = {
    {"strike", OptionField::Strike}, {"expiry", OptionField::Expiry},
    {"days_to_expiry", OptionField::DaysToExpiry}, {"is_call", OptionField::IsCall},
    {"is_put", OptionField::IsPut}, {"iv", OptionField::Iv},
    {"delta", OptionField::Delta}, {"gamma", OptionField::Gamma},
    {"theta", OptionField::Theta}, {"vega", OptionField::Vega}, {"rho", OptionField::Rho},
    {"intrinsic", OptionField::Intrinsic}, {"extrinsic", OptionField::Extrinsic},
    {"moneyness", OptionField::Moneyness}, {"option_oi", OptionField::Oi},
    {"option_prev_oi", OptionField::PrevOi}, {"option_oi_change", OptionField::OiChange},
    {"option_oi_change_pct", OptionField::OiChangePct},
    {"option_volume", OptionField::OptionVolume}, {"option_bid", OptionField::Bid},
    {"option_ask", OptionField::Ask}, {"pcr", OptionField::Pcr},
    {"pcr_volume", OptionField::PcrVolume}, {"call_wall", OptionField::CallWall},
    {"put_wall", OptionField::PutWall}, {"gex", OptionField::Gex},
    {"dex", OptionField::Dex}, {"vex", OptionField::Vex}, {"charm", OptionField::Charm},
    {"iv_rank", OptionField::IvRank}, {"iv_percentile", OptionField::IvPercentile},
    {"skew", OptionField::Skew}, {"term_structure", OptionField::TermStructure},
    {"straddle", OptionField::Straddle}, {"expected_move", OptionField::ExpectedMove},
    {"max_pain", OptionField::MaxPain}, {"unusual_volume", OptionField::UnusualVolume},
    {"flow_imbalance", OptionField::FlowImbalance}
};

bool marketField(std::string_view name, MarketField& field)
{
    for (const auto& entry : kMarketFields) {
        if (entry.name == name) {
            field = entry.field;
            return true;
        }
    }
    return false;
}

bool optionField(std::string_view name, OptionField& field)
{
    for (const auto& entry : kOptionFields) {
        if (entry.name == name) {
            field = entry.field;
            return true;
        }
    }
    return false;
}

PriceSource priceSourceFor(MarketField field, bool& ok)
{
    ok = true;
    switch (field) {
    case MarketField::Open: return PriceSource::Open;
    case MarketField::High: return PriceSource::High;
    case MarketField::Low: return PriceSource::Low;
    case MarketField::Close: return PriceSource::Close;
    case MarketField::Volume: return PriceSource::Volume;
    case MarketField::Turnover: return PriceSource::Turnover;
    case MarketField::Vwap: return PriceSource::Vwap;
    default:
        ok = false;
        return PriceSource::Close;
    }
}

// ---------------------------------------------------------------------------
// Compiler
// ---------------------------------------------------------------------------

struct CompileState {
    const ScannerConfig* config = nullptr;
    const IndicatorEngine* engine = nullptr;
    Timeframe defaultTimeframe = Timeframe::Day1;
};

std::string indicatorKey(const std::string& name, const std::vector<double>& params,
                         PriceSource source, Timeframe timeframe, int offset)
{
    std::ostringstream stream;
    stream << name << '|' << static_cast<int>(source) << '|' << static_cast<int>(timeframe)
           << '|' << offset;
    for (double param : params) stream << '|' << param;
    return stream.str();
}

class Compiler {
public:
    Compiler(CompileState& state, bool inCross)
        : m_state(state), m_inCross(inCross) {}

    bool compile(const Node& root, ExpressionProgram& program)
    {
        m_program = &program;
        compileNode(root, 0);
        if (!m_error.empty()) return false;
        program.maxStack = 64;
        return true;
    }

    [[nodiscard]] const std::string& error() const noexcept { return m_error; }

private:
    void fail(std::string message)
    {
        if (m_error.empty()) m_error = std::move(message);
    }

    void emit(OpCode op, int a = 0, int b = 0)
    {
        m_program->instructions.push_back(Instruction{op, a, b});
    }

    void pushConstant(double value)
    {
        m_program->constants.push_back(value);
        emit(OpCode::PushConst, static_cast<int>(m_program->constants.size() - 1));
    }

    bool constantNumber(const Node& node, double& value)
    {
        switch (node.kind) {
        case NodeKind::Number:
            value = node.number;
            return true;
        case NodeKind::Bool:
            value = node.number;
            return true;
        case NodeKind::Unary:
            if (node.unary == UnOp::Neg && node.args.size() == 1 &&
                constantNumber(*node.args[0], value)) {
                value = -value;
                return true;
            }
            return false;
        case NodeKind::Constant:
            if (m_state.config && m_state.config->hasConstant(node.text)) {
                value = m_state.config->constant(node.text);
                return true;
            }
            return false;
        default:
            return false;
        }
    }

    bool sourceNode(const Node& node, PriceSource& source, Timeframe& timeframe, bool& explicitTimeframe)
    {
        if (node.kind != NodeKind::Field) return false;
        bool ok = false;
        source = priceSourceFor(node.field, ok);
        if (!ok) return false;
        timeframe = node.timeframe;
        explicitTimeframe = node.timeframeExplicit;
        return true;
    }

    void compileNode(const Node& node, int offset)
    {
        if (!m_error.empty()) return;
        switch (node.kind) {
        case NodeKind::Number:
            pushConstant(node.number);
            return;
        case NodeKind::Bool:
            pushConstant(node.number);
            return;
        case NodeKind::Null:
            emit(OpCode::PushMissing);
            return;
        case NodeKind::String:
            fail("string literal is only valid inside fund(\"metric\") or field(\"name\")");
            return;
        case NodeKind::Field:
            compileField(node, offset);
            return;
        case NodeKind::Fundamental: {
            int slot = fundamentalSlot(node.text);
            if (slot < 0) return;
            emit(OpCode::LoadFundamental, slot);
            return;
        }
        case NodeKind::Option: {
            int slot = optionSlot(node.option);
            if (slot < 0) return;
            emit(OpCode::LoadOption, slot);
            return;
        }
        case NodeKind::Constant: {
            if (m_state.config && m_state.config->hasConstant(node.text)) {
                pushConstant(m_state.config->constant(node.text));
            } else {
                fail("unknown constant: " + node.text);
            }
            return;
        }
        case NodeKind::Unary: {
            if (node.args.size() != 1) {
                fail("unary operator requires one operand");
                return;
            }
            compileNode(*node.args[0], offset);
            emit(node.unary == UnOp::Neg ? OpCode::Neg : OpCode::Not);
            return;
        }
        case NodeKind::Binary:
            compileBinary(node, offset);
            return;
        case NodeKind::Ternary:
            compileIf(node, offset);
            return;
        case NodeKind::Call:
            compileCall(node, offset);
            return;
        case NodeKind::Index: {
            if (node.args.size() != 1) {
                fail("index expression requires one operand");
                return;
            }
            if (node.number < 0.0 || std::floor(node.number) != node.number) {
                fail("bar offset must be a non-negative integer");
                return;
            }
            compileNode(*node.args[0], offset + static_cast<int>(node.number));
            return;
        }
        }
    }

    void compileBinary(const Node& node, int offset)
    {
        if (node.args.size() != 2) {
            fail("binary operator requires two operands");
            return;
        }
        if (node.binary == BinOp::And || node.binary == BinOp::Or) {
            compileNode(*node.args[0], offset);
            const std::size_t jump = m_program->instructions.size();
            emit(node.binary == BinOp::And ? OpCode::JumpIfFalse : OpCode::JumpIfTrue, 0);
            compileNode(*node.args[1], offset);
            const std::size_t endJump = m_program->instructions.size();
            emit(OpCode::Jump, 0);
            m_program->instructions[jump].a = static_cast<int>(m_program->instructions.size());
            pushConstant(node.binary == BinOp::And ? 0.0 : 1.0);
            m_program->instructions[endJump].a = static_cast<int>(m_program->instructions.size());
            return;
        }
        if (node.binary == BinOp::CrossAbove || node.binary == BinOp::CrossBelow) {
            compileNode(*node.args[0], offset);
            compileNode(*node.args[1], offset);
            compileNode(*node.args[0], offset + 1);
            compileNode(*node.args[1], offset + 1);
            emit(node.binary == BinOp::CrossAbove ? OpCode::CrossAbove : OpCode::CrossBelow);
            return;
        }
        compileNode(*node.args[0], offset);
        compileNode(*node.args[1], offset);
        OpCode op = OpCode::Add;
        switch (node.binary) {
        case BinOp::Add: op = OpCode::Add; break;
        case BinOp::Sub: op = OpCode::Sub; break;
        case BinOp::Mul: op = OpCode::Mul; break;
        case BinOp::Div: op = OpCode::Div; break;
        case BinOp::Mod: op = OpCode::Mod; break;
        case BinOp::Pow: op = OpCode::Pow; break;
        case BinOp::Gt: op = OpCode::CmpGt; break;
        case BinOp::Ge: op = OpCode::CmpGe; break;
        case BinOp::Lt: op = OpCode::CmpLt; break;
        case BinOp::Le: op = OpCode::CmpLe; break;
        case BinOp::Eq: op = OpCode::CmpEq; break;
        case BinOp::Ne: op = OpCode::CmpNe; break;
        default: break;
        }
        emit(op);
    }

    void compileIf(const Node& node, int offset)
    {
        if (node.args.size() != 3) {
            fail("if/ternary requires three operands");
            return;
        }
        compileNode(*node.args[0], offset);
        const std::size_t elseJump = m_program->instructions.size();
        emit(OpCode::JumpIfFalse, 0);
        compileNode(*node.args[1], offset);
        const std::size_t endJump = m_program->instructions.size();
        emit(OpCode::Jump, 0);
        m_program->instructions[elseJump].a = static_cast<int>(m_program->instructions.size());
        compileNode(*node.args[2], offset);
        m_program->instructions[endJump].a = static_cast<int>(m_program->instructions.size());
    }

    int fundamentalSlot(std::string metric)
    {
        std::transform(metric.begin(), metric.end(), metric.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        auto it = m_fundamentalSlots.find(metric);
        if (it != m_fundamentalSlots.end()) return it->second;
        const int slot = static_cast<int>(m_program->fundamentals.size());
        m_program->fundamentals.push_back(FundamentalRequest{metric});
        m_fundamentalSlots[metric] = slot;
        return slot;
    }

    int optionSlot(OptionField field)
    {
        const std::string key = std::to_string(static_cast<int>(field));
        auto it = m_optionSlots.find(key);
        if (it != m_optionSlots.end()) return it->second;
        const int slot = static_cast<int>(m_program->options.size());
        m_program->options.push_back(OptionRequest{field});
        m_optionSlots[key] = slot;
        return slot;
    }

    void compileField(const Node& node, int offset)
    {
        MarketField field;
        if (marketField(node.text, field)) {
            const int encoded = static_cast<int>(field) |
                                (static_cast<int>(timeframeIndex(node.timeframeExplicit ? node.timeframe
                                                                                        : m_state.defaultTimeframe))
                                 << 16);
            emit(OpCode::LoadMarket, encoded, offset);
            return;
        }
        OptionField opt;
        if (optionField(node.text, opt)) {
            int slot = optionSlot(opt);
            if (slot >= 0) emit(OpCode::LoadOption, slot);
            return;
        }
        if (FundamentalEngine::isKnownMetric(node.text)) {
            int slot = fundamentalSlot(node.text);
            if (slot >= 0) emit(OpCode::LoadFundamental, slot);
            return;
        }
        if (m_state.config && m_state.config->hasConstant(node.text)) {
            pushConstant(m_state.config->constant(node.text));
            return;
        }
        fail("unknown field, metric or constant: " + node.text);
    }

    void compileCall(const Node& node, int offset)
    {
        const std::string& name = node.text;
        if (name == "if") {
            compileIf(node, offset);
            return;
        }
        if (name == "ref") {
            if (node.args.size() != 2) {
                fail("ref(expression, bars) requires two arguments");
                return;
            }
            double bars = 0.0;
            if (!constantNumber(*node.args[1], bars) || bars < 0.0 || std::floor(bars) != bars) {
                fail("ref offset must be a non-negative integer constant");
                return;
            }
            compileNode(*node.args[0], offset + static_cast<int>(bars));
            return;
        }
        if (name == "is_null" || name == "isnan" || name == "is_valid") {
            if (node.args.size() != 1) {
                fail(name + " requires one argument");
                return;
            }
            compileNode(*node.args[0], offset);
            emit(name == "is_valid" ? OpCode::IsValid : OpCode::IsNull);
            return;
        }
        if (name == "fund") {
            if (node.args.size() != 1 || node.args[0]->kind != NodeKind::String) {
                fail("fund(\"metric\") requires a string metric name");
                return;
            }
            int slot = fundamentalSlot(node.args[0]->text);
            if (slot >= 0) emit(OpCode::LoadFundamental, slot);
            return;
        }
        if (name == "field") {
            if (node.args.size() != 1 || node.args[0]->kind != NodeKind::String) {
                fail("field(\"name\") requires a string field name");
                return;
            }
            Node fieldNode;
            fieldNode.kind = NodeKind::Field;
            fieldNode.text = node.args[0]->text;
            fieldNode.timeframe = node.timeframe;
            fieldNode.timeframeExplicit = node.timeframeExplicit;
            compileField(fieldNode, offset);
            return;
        }
        if (name == "coalesce") {
            if (node.args.empty()) {
                fail("coalesce requires at least one argument");
                return;
            }
            for (const auto& arg : node.args) compileNode(*arg, offset);
            emit(OpCode::CallMath, static_cast<int>(MathFunc::Coalesce),
                 static_cast<int>(node.args.size()));
            return;
        }
        if (name == "rank" || name == "percentile" || name == "zscore" ||
            name == "cs_rank" || name == "cs_percentile" || name == "cs_zscore") {
            if (m_inCross) {
                fail("nested cross-sectional expressions are not supported");
                return;
            }
            if (node.args.size() != 1) {
                fail(name + " requires one argument");
                return;
            }
            auto operand = std::make_shared<ExpressionProgram>();
            operand->text = "cross(" + name + ")";
            Compiler sub(m_state, true);
            if (!sub.compile(*node.args[0], *operand)) {
                fail("cross-sectional operand: " + sub.error());
                return;
            }
            CrossKind kind = CrossKind::Rank;
            if (name.find("percentile") != std::string::npos) kind = CrossKind::Percentile;
            else if (name.find("zscore") != std::string::npos) kind = CrossKind::ZScore;
            const int slot = static_cast<int>(m_program->crosses.size());
            m_program->crosses.push_back(CrossRequest{kind, std::move(operand)});
            m_program->hasCrossSectional = true;
            emit(OpCode::LoadCross, slot);
            return;
        }

        MathFunc math;
        if (name == "abs") math = MathFunc::Abs;
        else if (name == "min") math = MathFunc::Min;
        else if (name == "max") math = MathFunc::Max;
        else if (name == "sqrt") math = MathFunc::Sqrt;
        else if (name == "log") math = MathFunc::Log;
        else if (name == "log10") math = MathFunc::Log10;
        else if (name == "exp") math = MathFunc::Exp;
        else if (name == "pow") math = MathFunc::Pow;
        else if (name == "floor") math = MathFunc::Floor;
        else if (name == "ceil") math = MathFunc::Ceil;
        else if (name == "round") math = MathFunc::Round;
        else if (name == "sign") math = MathFunc::Sign;
        else if (name == "clamp") math = MathFunc::Clamp;
        else if (name == "safe_div") math = MathFunc::SafeDiv;
        else if (name == "between") math = MathFunc::Between;
        else {
            compileIndicator(node, offset);
            return;
        }
        for (const auto& arg : node.args) compileNode(*arg, offset);
        emit(OpCode::CallMath, static_cast<int>(math), static_cast<int>(node.args.size()));
    }

    void compileIndicator(const Node& node, int offset)
    {
        const IndicatorSpec* spec = m_state.engine ? m_state.engine->find(node.text) : nullptr;
        if (!spec) {
            fail("unknown function or indicator: " + node.text);
            return;
        }
        std::size_t start = 0;
        PriceSource source = spec->defaultSource;
        Timeframe timeframe = node.timeframeExplicit ? node.timeframe : m_state.defaultTimeframe;
        if (spec->acceptsSource && !node.args.empty()) {
            PriceSource candidate;
            Timeframe sourceTimeframe = timeframe;
            bool sourceExplicit = false;
            if (sourceNode(*node.args[0], candidate, sourceTimeframe, sourceExplicit)) {
                source = candidate;
                if (sourceExplicit) timeframe = sourceTimeframe;
                start = 1;
            }
        }
        std::vector<double> params;
        for (std::size_t i = start; i < node.args.size(); ++i) {
            double value = 0.0;
            if (!constantNumber(*node.args[i], value)) {
                fail("indicator parameter must be a numeric constant in " + node.text);
                return;
            }
            params.push_back(value);
        }
        const int count = static_cast<int>(params.size());
        if (count < spec->minArgs || count > spec->maxArgs) {
            fail("indicator " + node.text + " expects between " + std::to_string(spec->minArgs) +
                 " and " + std::to_string(spec->maxArgs) + " numeric arguments");
            return;
        }
        const std::string key = indicatorKey(node.text, params, source, timeframe, offset);
        auto it = m_indicatorSlots.find(key);
        int slot = 0;
        if (it == m_indicatorSlots.end()) {
            slot = static_cast<int>(m_program->indicators.size());
            IndicatorRequest request;
            request.name = node.text;
            request.params = std::move(params);
            request.source = source;
            request.timeframe = timeframe;
            request.offset = offset;
            m_program->indicators.push_back(std::move(request));
            m_indicatorSlots[key] = slot;
        } else {
            slot = it->second;
        }
        emit(OpCode::LoadIndicator, slot);
    }

    CompileState& m_state;
    bool m_inCross = false;
    ExpressionProgram* m_program = nullptr;
    std::unordered_map<std::string, int> m_indicatorSlots;
    std::unordered_map<std::string, int> m_fundamentalSlots;
    std::unordered_map<std::string, int> m_optionSlots;
    std::string m_error;
};

// ---------------------------------------------------------------------------
// Evaluator
// ---------------------------------------------------------------------------

Value popValue(std::vector<Value>& stack)
{
    if (stack.empty()) return Value::missing();
    Value value = stack.back();
    stack.pop_back();
    return value;
}

void pushValue(std::vector<Value>& stack, Value value)
{
    stack.push_back(value);
}

Value arithmetic(OpCode op, Value a, Value b)
{
    if (!a.valid || !b.valid) return Value::missing();
    double value = 0.0;
    switch (op) {
    case OpCode::Add: value = a.number + b.number; break;
    case OpCode::Sub: value = a.number - b.number; break;
    case OpCode::Mul: value = a.number * b.number; break;
    case OpCode::Div:
        if (b.number == 0.0) return Value::missing();
        value = a.number / b.number;
        break;
    case OpCode::Mod:
        if (b.number == 0.0) return Value::missing();
        value = std::fmod(a.number, b.number);
        break;
    case OpCode::Pow: value = std::pow(a.number, b.number); break;
    default: return Value::missing();
    }
    return std::isfinite(value) ? Value::of(value) : Value::missing();
}

Value comparison(OpCode op, Value a, Value b)
{
    if (!a.valid || !b.valid) return Value::missing();
    bool result = false;
    switch (op) {
    case OpCode::CmpGt: result = a.number > b.number; break;
    case OpCode::CmpGe: result = a.number >= b.number; break;
    case OpCode::CmpLt: result = a.number < b.number; break;
    case OpCode::CmpLe: result = a.number <= b.number; break;
    case OpCode::CmpEq: result = a.number == b.number; break;
    case OpCode::CmpNe: result = a.number != b.number; break;
    default: return Value::missing();
    }
    return Value::of(result ? 1.0 : 0.0);
}

Value callMath(MathFunc func, std::span<const Value> args)
{
    auto missing = [&]() { return Value::missing(); };
    switch (func) {
    case MathFunc::Abs:
        if (args.size() != 1 || !args[0].valid) return missing();
        return Value::of(std::abs(args[0].number));
    case MathFunc::Min:
        if (args.empty()) return missing();
        {
            double value = args[0].number;
            for (const auto& arg : args) {
                if (!arg.valid) return missing();
                value = std::min(value, arg.number);
            }
            return Value::of(value);
        }
    case MathFunc::Max:
        if (args.empty()) return missing();
        {
            double value = args[0].number;
            for (const auto& arg : args) {
                if (!arg.valid) return missing();
                value = std::max(value, arg.number);
            }
            return Value::of(value);
        }
    case MathFunc::Sqrt:
        if (args.size() != 1 || !args[0].valid || args[0].number < 0.0) return missing();
        return Value::of(std::sqrt(args[0].number));
    case MathFunc::Log:
        if (args.size() != 1 || !args[0].valid || args[0].number <= 0.0) return missing();
        return Value::of(std::log(args[0].number));
    case MathFunc::Log10:
        if (args.size() != 1 || !args[0].valid || args[0].number <= 0.0) return missing();
        return Value::of(std::log10(args[0].number));
    case MathFunc::Exp:
        if (args.size() != 1 || !args[0].valid) return missing();
        return Value::of(std::exp(args[0].number));
    case MathFunc::Pow:
        if (args.size() != 2 || !args[0].valid || !args[1].valid) return missing();
        return Value::of(std::pow(args[0].number, args[1].number));
    case MathFunc::Floor:
        if (args.size() != 1 || !args[0].valid) return missing();
        return Value::of(std::floor(args[0].number));
    case MathFunc::Ceil:
        if (args.size() != 1 || !args[0].valid) return missing();
        return Value::of(std::ceil(args[0].number));
    case MathFunc::Round:
        if (args.size() != 1 || !args[0].valid) return missing();
        return Value::of(std::round(args[0].number));
    case MathFunc::Sign:
        if (args.size() != 1 || !args[0].valid) return missing();
        return Value::of(args[0].number > 0.0 ? 1.0 : (args[0].number < 0.0 ? -1.0 : 0.0));
    case MathFunc::Clamp:
        if (args.size() != 3 || !args[0].valid || !args[1].valid || !args[2].valid) return missing();
        return Value::of(std::clamp(args[0].number, args[1].number, args[2].number));
    case MathFunc::SafeDiv:
        if (args.size() < 2 || !args[0].valid || !args[1].valid || args[1].number == 0.0) {
            return args.size() >= 3 ? args[2] : missing();
        }
        return Value::of(args[0].number / args[1].number);
    case MathFunc::IsNull:
        if (args.size() != 1) return missing();
        return Value::of(args[0].valid ? 0.0 : 1.0);
    case MathFunc::IsValid:
        if (args.size() != 1) return missing();
        return Value::of(args[0].valid ? 1.0 : 0.0);
    case MathFunc::Coalesce:
        for (const auto& arg : args) {
            if (arg.valid) return arg;
        }
        return missing();
    case MathFunc::Between:
        if (args.size() != 3 || !args[0].valid || !args[1].valid || !args[2].valid) return missing();
        return Value::of(args[0].number >= args[1].number && args[0].number <= args[2].number ? 1.0 : 0.0);
    }
    return missing();
}

} // namespace

Value evaluateProgram(const ExpressionProgram& program,
                      const EvalContext& context,
                      InstrumentId instrument,
                      std::vector<Value>& stack)
{
    stack.clear();
    if (stack.capacity() < 256) stack.reserve(256);
    const auto& instructions = program.instructions;
    std::size_t ip = 0;
    while (ip < instructions.size()) {
        const Instruction& instruction = instructions[ip];
        switch (instruction.op) {
        case OpCode::PushConst:
            if (instruction.a < 0 || static_cast<std::size_t>(instruction.a) >= program.constants.size()) {
                pushValue(stack, Value::missing());
            } else {
                pushValue(stack, Value::of(program.constants[static_cast<std::size_t>(instruction.a)]));
            }
            ++ip;
            break;
        case OpCode::PushMissing:
            pushValue(stack, Value::missing());
            ++ip;
            break;
        case OpCode::LoadMarket: {
            const MarketField field = static_cast<MarketField>(instruction.a & 0xFFFF);
            const Timeframe tf = static_cast<Timeframe>((instruction.a >> 16) & 0xFF);
            pushValue(stack, context.market ? context.market->marketValue(instrument, field, instruction.b, tf)
                                            : Value::missing());
            ++ip;
            break;
        }
        case OpCode::LoadFundamental: {
            Value value = Value::missing();
            if (context.prepared && instruction.a >= 0 &&
                static_cast<std::size_t>(instruction.a) < context.prepared->fundamentals.size()) {
                const auto& column = context.prepared->fundamentals[static_cast<std::size_t>(instruction.a)];
                if (instrument < column.size()) value = column[instrument];
            }
            pushValue(stack, value);
            ++ip;
            break;
        }
        case OpCode::LoadOption: {
            Value value = Value::missing();
            if (context.prepared && instruction.a >= 0 &&
                static_cast<std::size_t>(instruction.a) < context.prepared->options.size()) {
                const auto& column = context.prepared->options[static_cast<std::size_t>(instruction.a)];
                if (instrument < column.size()) value = column[instrument];
            }
            pushValue(stack, value);
            ++ip;
            break;
        }
        case OpCode::LoadIndicator: {
            Value value = Value::missing();
            if (context.prepared && instruction.a >= 0 &&
                static_cast<std::size_t>(instruction.a) < context.prepared->indicators.size()) {
                const auto& column = context.prepared->indicators[static_cast<std::size_t>(instruction.a)];
                if (instrument < column.size()) value = column[instrument];
            }
            pushValue(stack, value);
            ++ip;
            break;
        }
        case OpCode::LoadCross: {
            Value value = Value::missing();
            if (context.prepared && instruction.a >= 0 &&
                static_cast<std::size_t>(instruction.a) < context.prepared->crossResults.size()) {
                const auto& column = context.prepared->crossResults[static_cast<std::size_t>(instruction.a)];
                if (instrument < column.size()) value = column[instrument];
            }
            pushValue(stack, value);
            ++ip;
            break;
        }
        case OpCode::Add:
        case OpCode::Sub:
        case OpCode::Mul:
        case OpCode::Div:
        case OpCode::Mod:
        case OpCode::Pow: {
            Value b = popValue(stack);
            Value a = popValue(stack);
            pushValue(stack, arithmetic(instruction.op, a, b));
            ++ip;
            break;
        }
        case OpCode::Neg: {
            Value value = popValue(stack);
            pushValue(stack, value.valid ? Value::of(-value.number) : Value::missing());
            ++ip;
            break;
        }
        case OpCode::Not: {
            Value value = popValue(stack);
            pushValue(stack, value.valid ? Value::of(value.number == 0.0 ? 1.0 : 0.0)
                                         : Value::missing());
            ++ip;
            break;
        }
        case OpCode::CmpGt:
        case OpCode::CmpGe:
        case OpCode::CmpLt:
        case OpCode::CmpLe:
        case OpCode::CmpEq:
        case OpCode::CmpNe: {
            Value b = popValue(stack);
            Value a = popValue(stack);
            pushValue(stack, comparison(instruction.op, a, b));
            ++ip;
            break;
        }
        case OpCode::CrossAbove:
        case OpCode::CrossBelow: {
            Value b1 = popValue(stack);
            Value a1 = popValue(stack);
            Value b0 = popValue(stack);
            Value a0 = popValue(stack);
            if (!a0.valid || !b0.valid || !a1.valid || !b1.valid) {
                pushValue(stack, Value::missing());
            } else {
                const bool above = a0.number > b0.number && a1.number <= b1.number;
                const bool below = a0.number < b0.number && a1.number >= b1.number;
                pushValue(stack, Value::of((instruction.op == OpCode::CrossAbove ? above : below) ? 1.0 : 0.0));
            }
            ++ip;
            break;
        }
        case OpCode::JumpIfFalse: {
            Value value = popValue(stack);
            if (!value.valid || value.number <= 0.0) ip = static_cast<std::size_t>(instruction.a);
            else ++ip;
            break;
        }
        case OpCode::JumpIfTrue: {
            Value value = popValue(stack);
            if (value.valid && value.number > 0.0) ip = static_cast<std::size_t>(instruction.a);
            else ++ip;
            break;
        }
        case OpCode::Jump:
            ip = static_cast<std::size_t>(instruction.a);
            break;
        case OpCode::JumpIfValidKeep:
            if (!stack.empty() && stack.back().valid) ip = static_cast<std::size_t>(instruction.a);
            else ++ip;
            break;
        case OpCode::Pop:
            (void)popValue(stack);
            ++ip;
            break;
        case OpCode::IsNull: {
            Value value = popValue(stack);
            pushValue(stack, Value::of(value.valid ? 0.0 : 1.0));
            ++ip;
            break;
        }
        case OpCode::IsValid: {
            Value value = popValue(stack);
            pushValue(stack, Value::of(value.valid ? 1.0 : 0.0));
            ++ip;
            break;
        }
        case OpCode::CallMath: {
            const int argc = instruction.b;
            if (argc < 0 || argc > 16) {
                pushValue(stack, Value::missing());
                ++ip;
                break;
            }
            std::array<Value, 16> args;
            for (int i = argc - 1; i >= 0; --i) args[static_cast<std::size_t>(i)] = popValue(stack);
            pushValue(stack, callMath(static_cast<MathFunc>(instruction.a),
                                      std::span<const Value>(args.data(), static_cast<std::size_t>(argc))));
            ++ip;
            break;
        }
        case OpCode::Halt:
            ip = instructions.size();
            break;
        }
    }
    return stack.empty() ? Value::missing() : stack.back();
}

// ---------------------------------------------------------------------------
// Public helpers
// ---------------------------------------------------------------------------

CompiledExpression::CompiledExpression(std::shared_ptr<const ExpressionProgram> program)
    : m_program(std::move(program))
{
}

const std::string& CompiledExpression::text() const noexcept
{
    static const std::string empty;
    return m_program ? m_program->text : empty;
}

bool isTimeframeName(std::string_view name)
{
    const std::string key = lower(name);
    return key == "tick" || key == "1s" || key == "5s" || key == "1m" || key == "5m" ||
           key == "15m" || key == "1h" || key == "1d" || key == "1w" || key == "month" ||
           key == "daily" || key == "weekly" || key == "hourly" || key == "minute" ||
           key == "second";
}

Timeframe timeframeFromName(std::string_view name, Timeframe fallback)
{
    const std::string key = lower(name);
    if (key == "tick") return Timeframe::Tick;
    if (key == "1s" || key == "second") return Timeframe::Second1;
    if (key == "5s") return Timeframe::Second5;
    if (key == "1m" || key == "minute") return Timeframe::Minute1;
    if (key == "5m") return Timeframe::Minute5;
    if (key == "15m") return Timeframe::Minute15;
    if (key == "1h" || key == "hourly") return Timeframe::Hour1;
    if (key == "1d" || key == "daily") return Timeframe::Day1;
    if (key == "1w" || key == "weekly") return Timeframe::Week1;
    if (key == "month" || key == "monthly") return Timeframe::Month1;
    return fallback;
}

Result<CompiledExpression> compileExpression(std::string_view text, const CompileOptions& options)
{
    Lexer lexer(text);
    auto tokens = lexer.run();
    if (!tokens) return tokens.error();
    Parser parser(std::move(tokens.value()));
    auto root = parser.parse();
    if (!root) return "expression parse error: " + parser.error();

    static const IndicatorEngine defaultEngine;
    const IndicatorEngine& engine = options.indicators ? *options.indicators : defaultEngine;
    const ScannerConfig emptyConfig;
    const ScannerConfig& config = options.config ? *options.config : emptyConfig;

    auto program = std::make_shared<ExpressionProgram>();
    program->text = std::string(text);
    CompileState state;
    state.config = &config;
    state.engine = &engine;
    state.defaultTimeframe = config.primaryTimeframe;
    Compiler compiler(state, false);
    if (!compiler.compile(*root, *program)) {
        return "expression compile error: " + compiler.error();
    }
    return CompiledExpression(std::move(program));
}

} // namespace vc::scanner
