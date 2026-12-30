#pragma once
#include <string>
#include <vector>
#include <map>
#include <sstream>
#include <stdexcept>
#include <cctype>
#include <cstdio>

class JsonValue
{
public:
    enum class Type { Null, Bool, Number, String, Array, Object };

    Type type = Type::Null;
    bool boolValue = false;
    double numberValue = 0.0;
    std::string stringValue;
    std::vector<JsonValue> arrayValue;
    std::map<std::string, JsonValue> objectValue;

    JsonValue() = default;
    static JsonValue MakeNull() { return JsonValue(); }
    static JsonValue MakeBool(bool b) { JsonValue v; v.type = Type::Bool; v.boolValue = b; return v; }
    static JsonValue MakeNumber(double d) { JsonValue v; v.type = Type::Number; v.numberValue = d; return v; }
    static JsonValue MakeString(const std::string& s) { JsonValue v; v.type = Type::String; v.stringValue = s; return v; }
    static JsonValue MakeObject() { JsonValue v; v.type = Type::Object; return v; }
    static JsonValue MakeArray() { JsonValue v; v.type = Type::Array; return v; }

    bool IsNull() const { return type == Type::Null; }
    bool HasKey(const std::string& k) const { return type == Type::Object && objectValue.count(k) > 0; }

    const JsonValue& operator[](const std::string& key) const
    {
        static JsonValue nullVal;
        auto it = objectValue.find(key);
        return it != objectValue.end() ? it->second : nullVal;
    }
    JsonValue& operator[](const std::string& key) { type = Type::Object; return objectValue[key]; }

    std::string AsString(const std::string& def = "") const { return type == Type::String ? stringValue : def; }
    double AsNumber(double def = 0.0) const { return type == Type::Number ? numberValue : def; }
    bool AsBool(bool def = false) const { return type == Type::Bool ? boolValue : def; }

    std::string Dump() const { std::ostringstream out; DumpTo(out); return out.str(); }

private:
    static void EscapeTo(std::ostringstream& out, const std::string& s)
    {
        out << '"';
        for (unsigned char c : s)
        {
            switch (c)
            {
                case '"':  out << "\\\""; break;
                case '\\': out << "\\\\"; break;
                case '\n': out << "\\n"; break;
                case '\r': out << "\\r"; break;
                case '\t': out << "\\t"; break;
                default:
                    if (c < 0x20) { char buf[8]; std::snprintf(buf, sizeof(buf), "\\u%04x", c); out << buf; }
                    else out << static_cast<char>(c);
            }
        }
        out << '"';
    }

    void DumpTo(std::ostringstream& out) const
    {
        switch (type)
        {
            case Type::Null:  out << "null"; break;
            case Type::Bool:  out << (boolValue ? "true" : "false"); break;
            case Type::Number:
                if (numberValue == static_cast<long long>(numberValue)) out << static_cast<long long>(numberValue);
                else out << numberValue;
                break;
            case Type::String: EscapeTo(out, stringValue); break;
            case Type::Array:
                out << '[';
                for (size_t i = 0; i < arrayValue.size(); ++i) { if (i) out << ','; arrayValue[i].DumpTo(out); }
                out << ']';
                break;
            case Type::Object:
                out << '{';
                bool first = true;
                for (auto& [k, v] : objectValue) { if (!first) out << ','; first = false; EscapeTo(out, k); out << ':'; v.DumpTo(out); }
                out << '}';
                break;
        }
    }
};

class JsonParser
{
public:
    static JsonValue Parse(const std::string& text)
    {
        JsonParser p(text);
        p.SkipWhitespace();
        return p.ParseValue();
    }

private:
    const std::string& m_text;
    size_t m_pos = 0;
    explicit JsonParser(const std::string& text) : m_text(text) {}

    char Peek() const { return m_pos < m_text.size() ? m_text[m_pos] : '\0'; }
    char Next() { return m_pos < m_text.size() ? m_text[m_pos++] : '\0'; }
    void SkipWhitespace() { while (m_pos < m_text.size() && std::isspace((unsigned char)m_text[m_pos])) ++m_pos; }
    [[noreturn]] void Fail(const char* msg) { throw std::runtime_error(std::string("JSON parse error: ") + msg); }

    JsonValue ParseValue()
    {
        SkipWhitespace();
        char c = Peek();
        if (c == '{') return ParseObject();
        if (c == '[') return ParseArray();
        if (c == '"') return JsonValue::MakeString(ParseString());
        if (c == 't' || c == 'f') return ParseBool();
        if (c == 'n') { ExpectLiteral("null"); return JsonValue::MakeNull(); }
        if (c == '-' || std::isdigit((unsigned char)c)) return ParseNumber();
        Fail("unexpected character");
    }

    void ExpectLiteral(const char* lit) { for (const char* p = lit; *p; ++p) if (Next() != *p) Fail("invalid literal"); }

    JsonValue ParseBool()
    {
        if (Peek() == 't') { ExpectLiteral("true"); return JsonValue::MakeBool(true); }
        ExpectLiteral("false");
        return JsonValue::MakeBool(false);
    }

    std::string ParseString()
    {
        if (Next() != '"') Fail("expected '\"'");
        std::string out;
        while (true)
        {
            char c = Next();
            if (c == '\0') Fail("unterminated string");
            if (c == '"') break;
            if (c == '\\')
            {
                char e = Next();
                switch (e)
                {
                    case '"': out += '"'; break;
                    case '\\': out += '\\'; break;
                    case '/': out += '/'; break;
                    case 'n': out += '\n'; break;
                    case 't': out += '\t'; break;
                    case 'r': out += '\r'; break;
                    case 'b': out += '\b'; break;
                    case 'f': out += '\f'; break;
                    case 'u':
                    {
                        int code = 0;
                        for (int i = 0; i < 4; ++i)
                        {
                            char h = Next(); code <<= 4;
                            if (h >= '0' && h <= '9') code |= (h - '0');
                            else if (h >= 'a' && h <= 'f') code |= (h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') code |= (h - 'A' + 10);
                            else Fail("bad \\u escape");
                        }
                        if (code < 0x80) out += (char)code;
                        else if (code < 0x800) { out += (char)(0xC0 | (code >> 6)); out += (char)(0x80 | (code & 0x3F)); }
                        else { out += (char)(0xE0 | (code >> 12)); out += (char)(0x80 | ((code >> 6) & 0x3F)); out += (char)(0x80 | (code & 0x3F)); }
                        break;
                    }
                    default: Fail("bad escape");
                }
            }
            else out += c;
        }
        return out;
    }

    JsonValue ParseNumber()
    {
        size_t start = m_pos;
        if (Peek() == '-') ++m_pos;
        while (std::isdigit((unsigned char)Peek())) ++m_pos;
        if (Peek() == '.') { ++m_pos; while (std::isdigit((unsigned char)Peek())) ++m_pos; }
        if (Peek() == 'e' || Peek() == 'E') { ++m_pos; if (Peek() == '+' || Peek() == '-') ++m_pos; while (std::isdigit((unsigned char)Peek())) ++m_pos; }
        return JsonValue::MakeNumber(std::stod(m_text.substr(start, m_pos - start)));
    }

    JsonValue ParseArray()
    {
        JsonValue arr = JsonValue::MakeArray();
        Next(); SkipWhitespace();
        if (Peek() == ']') { Next(); return arr; }
        while (true)
        {
            arr.arrayValue.push_back(ParseValue());
            SkipWhitespace();
            char c = Next();
            if (c == ']') break;
            if (c != ',') Fail("expected ',' or ']'");
            SkipWhitespace();
        }
        return arr;
    }

    JsonValue ParseObject()
    {
        JsonValue obj = JsonValue::MakeObject();
        Next(); SkipWhitespace();
        if (Peek() == '}') { Next(); return obj; }
        while (true)
        {
            SkipWhitespace();
            std::string key = ParseString();
            SkipWhitespace();
            if (Next() != ':') Fail("expected ':'");
            obj.objectValue[key] = ParseValue();
            SkipWhitespace();
            char c = Next();
            if (c == '}') break;
            if (c != ',') Fail("expected ',' or '}'");
        }
        return obj;
    }
};