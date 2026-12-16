#include "internal/json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iomanip>
#include <sstream>

namespace vc::scanner::detail {
namespace {

const Json kNull{};

void appendEscaped(std::string& out, std::string_view value)
{
    out.push_back('"');
    for (unsigned char c : value) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[7];
                std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    out.push_back('"');
}

void appendIndent(std::string& out, int depth)
{
    out.append(static_cast<std::size_t>(depth) * 2, ' ');
}

void dumpValue(const Json& json, std::string& out, int indent, int depth)
{
    if (json.isNull()) {
        out += "null";
    } else if (json.isBool()) {
        out += json.asBool() ? "true" : "false";
    } else if (json.isNumber()) {
        double value = json.asDouble();
        if (!std::isfinite(value)) {
            out += "null";
        } else {
            std::ostringstream stream;
            stream << std::setprecision(17) << value;
            out += stream.str();
        }
    } else if (json.isString()) {
        appendEscaped(out, json.asString());
    } else if (json.isArray()) {
        const auto& array = json.asArray();
        out.push_back('[');
        if (!array.empty()) {
            for (std::size_t i = 0; i < array.size(); ++i) {
                if (i) out.push_back(',');
                if (indent >= 0) {
                    out.push_back('\n');
                    appendIndent(out, depth + 1);
                }
                dumpValue(array[i], out, indent, depth + 1);
            }
            if (indent >= 0) {
                out.push_back('\n');
                appendIndent(out, depth);
            }
        }
        out.push_back(']');
    } else {
        const auto& object = json.asObject();
        out.push_back('{');
        if (!object.empty()) {
            std::size_t i = 0;
            for (const auto& [key, value] : object) {
                if (i++) out.push_back(',');
                if (indent >= 0) {
                    out.push_back('\n');
                    appendIndent(out, depth + 1);
                }
                appendEscaped(out, key);
                out.push_back(':');
                if (indent >= 0) out.push_back(' ');
                dumpValue(value, out, indent, depth + 1);
            }
            if (indent >= 0) {
                out.push_back('\n');
                appendIndent(out, depth);
            }
        }
        out.push_back('}');
    }
}

class Parser {
public:
    Parser(std::string_view text, std::string& error) : m_text(text), m_error(error) {}

    bool parse(Json& out)
    {
        skip();
        if (!parseValue(out)) return false;
        skip();
        if (m_pos != m_text.size()) return fail("unexpected trailing characters");
        return true;
    }

private:
    bool fail(std::string_view message)
    {
        m_error = std::string(message) + " at byte " + std::to_string(m_pos);
        return false;
    }

    void skip()
    {
        while (m_pos < m_text.size()) {
            char c = m_text[m_pos];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                ++m_pos;
            } else {
                break;
            }
        }
    }

    bool consume(std::string_view token)
    {
        if (m_text.substr(m_pos, token.size()) == token) {
            m_pos += token.size();
            return true;
        }
        return false;
    }

    bool parseValue(Json& out)
    {
        if (m_pos >= m_text.size()) return fail("unexpected end of input");
        char c = m_text[m_pos];
        if (c == '"') {
            std::string value;
            if (!parseString(value)) return false;
            out = Json(std::move(value));
            return true;
        }
        if (c == '{') return parseObject(out);
        if (c == '[') return parseArray(out);
        if (c == 't') {
            if (!consume("true")) return fail("invalid literal");
            out = Json(true);
            return true;
        }
        if (c == 'f') {
            if (!consume("false")) return fail("invalid literal");
            out = Json(false);
            return true;
        }
        if (c == 'n') {
            if (!consume("null")) return fail("invalid literal");
            out = Json();
            return true;
        }
        return parseNumber(out);
    }

    bool parseString(std::string& out)
    {
        if (m_pos >= m_text.size() || m_text[m_pos] != '"') return fail("expected string");
        ++m_pos;
        out.clear();
        while (m_pos < m_text.size()) {
            unsigned char c = static_cast<unsigned char>(m_text[m_pos++]);
            if (c == '"') return true;
            if (c != '\\') {
                out.push_back(static_cast<char>(c));
                continue;
            }
            if (m_pos >= m_text.size()) return fail("unterminated escape");
            char esc = m_text[m_pos++];
            switch (esc) {
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/': out.push_back('/'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u': {
                if (m_pos + 4 > m_text.size()) return fail("invalid unicode escape");
                unsigned value = 0;
                for (int i = 0; i < 4; ++i) {
                    char hex = m_text[m_pos++];
                    value <<= 4;
                    if (hex >= '0' && hex <= '9') value |= static_cast<unsigned>(hex - '0');
                    else if (hex >= 'a' && hex <= 'f') value |= static_cast<unsigned>(hex - 'a' + 10);
                    else if (hex >= 'A' && hex <= 'F') value |= static_cast<unsigned>(hex - 'A' + 10);
                    else return fail("invalid unicode escape");
                }
                if (value <= 0x7F) {
                    out.push_back(static_cast<char>(value));
                } else if (value <= 0x7FF) {
                    out.push_back(static_cast<char>(0xC0 | (value >> 6)));
                    out.push_back(static_cast<char>(0x80 | (value & 0x3F)));
                } else {
                    out.push_back(static_cast<char>(0xE0 | (value >> 12)));
                    out.push_back(static_cast<char>(0x80 | ((value >> 6) & 0x3F)));
                    out.push_back(static_cast<char>(0x80 | (value & 0x3F)));
                }
                break;
            }
            default:
                return fail("invalid escape sequence");
            }
        }
        return fail("unterminated string");
    }

    bool parseNumber(Json& out)
    {
        std::size_t start = m_pos;
        if (m_pos < m_text.size() && (m_text[m_pos] == '-' || m_text[m_pos] == '+')) ++m_pos;
        bool digits = false;
        while (m_pos < m_text.size() && m_text[m_pos] >= '0' && m_text[m_pos] <= '9') {
            ++m_pos;
            digits = true;
        }
        if (m_pos < m_text.size() && m_text[m_pos] == '.') {
            ++m_pos;
            while (m_pos < m_text.size() && m_text[m_pos] >= '0' && m_text[m_pos] <= '9') {
                ++m_pos;
                digits = true;
            }
        }
        if (digits && m_pos < m_text.size() && (m_text[m_pos] == 'e' || m_text[m_pos] == 'E')) {
            ++m_pos;
            if (m_pos < m_text.size() && (m_text[m_pos] == '-' || m_text[m_pos] == '+')) ++m_pos;
            bool expDigits = false;
            while (m_pos < m_text.size() && m_text[m_pos] >= '0' && m_text[m_pos] <= '9') {
                ++m_pos;
                expDigits = true;
            }
            if (!expDigits) return fail("invalid exponent");
        }
        if (!digits) return fail("invalid number");
        std::string token(m_text.substr(start, m_pos - start));
        char* end = nullptr;
        double value = std::strtod(token.c_str(), &end);
        if (end == token.c_str() || *end != '\0') return fail("invalid number");
        out = Json(value);
        return true;
    }

    bool parseArray(Json& out)
    {
        ++m_pos; // [
        Json::Array array;
        skip();
        if (m_pos < m_text.size() && m_text[m_pos] == ']') {
            ++m_pos;
            out = Json(std::move(array));
            return true;
        }
        while (true) {
            Json value;
            skip();
            if (!parseValue(value)) return false;
            array.push_back(std::move(value));
            skip();
            if (m_pos >= m_text.size()) return fail("unterminated array");
            if (m_text[m_pos] == ',') {
                ++m_pos;
                continue;
            }
            if (m_text[m_pos] == ']') {
                ++m_pos;
                break;
            }
            return fail("expected ',' or ']'");
        }
        out = Json(std::move(array));
        return true;
    }

    bool parseObject(Json& out)
    {
        ++m_pos; // {
        Json::Object object;
        skip();
        if (m_pos < m_text.size() && m_text[m_pos] == '}') {
            ++m_pos;
            out = Json(std::move(object));
            return true;
        }
        while (true) {
            skip();
            std::string key;
            if (!parseString(key)) return false;
            skip();
            if (m_pos >= m_text.size() || m_text[m_pos] != ':') return fail("expected ':'");
            ++m_pos;
            Json value;
            skip();
            if (!parseValue(value)) return false;
            object.insert_or_assign(std::move(key), std::move(value));
            skip();
            if (m_pos >= m_text.size()) return fail("unterminated object");
            if (m_text[m_pos] == ',') {
                ++m_pos;
                continue;
            }
            if (m_text[m_pos] == '}') {
                ++m_pos;
                break;
            }
            return fail("expected ',' or '}'");
        }
        out = Json(std::move(object));
        return true;
    }

    std::string_view m_text;
    std::string& m_error;
    std::size_t m_pos = 0;
};

} // namespace

bool Json::asBool(bool fallback) const noexcept
{
    if (const auto* value = std::get_if<bool>(&m_value)) return *value;
    if (const auto* value = std::get_if<double>(&m_value)) return *value != 0.0;
    return fallback;
}

double Json::asDouble(double fallback) const noexcept
{
    if (const auto* value = std::get_if<double>(&m_value)) return *value;
    if (const auto* value = std::get_if<bool>(&m_value)) return *value ? 1.0 : 0.0;
    return fallback;
}

std::int64_t Json::asInt(std::int64_t fallback) const noexcept
{
    if (const auto* value = std::get_if<double>(&m_value)) {
        return std::isfinite(*value) ? static_cast<std::int64_t>(*value) : fallback;
    }
    return fallback;
}

std::string Json::asString(std::string fallback) const
{
    if (const auto* value = std::get_if<std::string>(&m_value)) return *value;
    return fallback;
}

const Json::Array& Json::asArray() const
{
    static const Array empty;
    if (const auto* value = std::get_if<Array>(&m_value)) return *value;
    return empty;
}

const Json::Object& Json::asObject() const
{
    static const Object empty;
    if (const auto* value = std::get_if<Object>(&m_value)) return *value;
    return empty;
}

std::size_t Json::size() const noexcept
{
    if (const auto* value = std::get_if<Array>(&m_value)) return value->size();
    if (const auto* value = std::get_if<Object>(&m_value)) return value->size();
    if (const auto* value = std::get_if<std::string>(&m_value)) return value->size();
    return 0;
}

bool Json::contains(std::string_view key) const
{
    return find(key) != nullptr;
}

const Json& Json::at(std::string_view key) const
{
    const Json* value = find(key);
    return value ? *value : kNull;
}

const Json& Json::at(std::size_t index) const
{
    if (const auto* value = std::get_if<Array>(&m_value)) {
        if (index < value->size()) return (*value)[index];
    }
    return kNull;
}

const Json* Json::find(std::string_view key) const
{
    if (const auto* object = std::get_if<Object>(&m_value)) {
        auto it = object->find(std::string(key));
        if (it != object->end()) return &it->second;
    }
    return nullptr;
}

std::string Json::dump(int indent) const
{
    std::string out;
    dumpValue(*this, out, indent, 0);
    return out;
}

bool Json::parse(std::string_view text, Json& out, std::string& error)
{
    error.clear();
    Parser parser(text, error);
    return parser.parse(out);
}

} // namespace vc::scanner::detail
