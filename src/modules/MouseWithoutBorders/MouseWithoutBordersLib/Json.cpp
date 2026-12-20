#include "Json.h"

#include <charconv>
#include <cmath>
#include <cstdio>

namespace mwb::json
{
    Value::Value(const Value& other) :
        m_kind(other.m_kind), m_bool(other.m_bool), m_num(other.m_num), m_int(other.m_int), m_isInt(other.m_isInt), m_str(other.m_str)
    {
        if (other.m_arr)
            m_arr = std::make_unique<Array>(*other.m_arr);
        if (other.m_obj)
            m_obj = std::make_unique<Object>(*other.m_obj);
    }

    Value& Value::operator=(const Value& other)
    {
        if (this != &other)
        {
            Value copy(other);
            *this = std::move(copy);
        }
        return *this;
    }

    std::optional<int64_t> Value::AsInt() const noexcept
    {
        if (m_kind != Kind::Number)
            return std::nullopt;
        if (m_isInt)
            return m_int;
        if (!std::isfinite(m_num) || std::floor(m_num) != m_num || m_num < -9.2e18 || m_num > 9.2e18)
            return std::nullopt;
        return static_cast<int64_t>(m_num);
    }

    const Array& Value::AsArray() const
    {
        static const Array empty;
        return m_arr ? *m_arr : empty;
    }

    Array& Value::AsArray()
    {
        if (!m_arr)
        {
            *this = Value(Array{});
        }
        return *m_arr;
    }

    const Object& Value::AsObject() const
    {
        static const Object empty;
        return m_obj ? *m_obj : empty;
    }

    Object& Value::AsObject()
    {
        if (!m_obj)
        {
            *this = Value(Object{});
        }
        return *m_obj;
    }

    const Value* Value::Find(std::string_view key) const
    {
        if (m_kind != Kind::Object || !m_obj)
            return nullptr;
        for (const auto& [k, v] : *m_obj)
            if (k == key)
                return &v;
        return nullptr;
    }

    Value* Value::Find(std::string_view key)
    {
        if (m_kind != Kind::Object || !m_obj)
            return nullptr;
        for (auto& [k, v] : *m_obj)
            if (k == key)
                return &v;
        return nullptr;
    }

    void Value::Set(std::string_view key, Value v)
    {
        if (m_kind != Kind::Object)
            *this = Value(Object{});
        if (Value* existing = Find(key))
        {
            *existing = std::move(v);
            return;
        }
        m_obj->emplace_back(std::string(key), std::move(v));
    }

    bool Value::Remove(std::string_view key)
    {
        if (m_kind != Kind::Object || !m_obj)
            return false;
        for (auto it = m_obj->begin(); it != m_obj->end(); ++it)
        {
            if (it->first == key)
            {
                m_obj->erase(it);
                return true;
            }
        }
        return false;
    }

    // ---- Parser ---------------------------------------------------------------------------------
    namespace
    {
        constexpr int MaxDepth = 64;

        class Parser
        {
        public:
            explicit Parser(std::string_view t) : m_t(t) {}

            std::optional<Value> ParseDocument()
            {
                // Skip UTF-8 BOM.
                if (m_t.size() >= 3 && static_cast<unsigned char>(m_t[0]) == 0xEF && static_cast<unsigned char>(m_t[1]) == 0xBB && static_cast<unsigned char>(m_t[2]) == 0xBF)
                    m_p = 3;
                Value v;
                if (!ParseValue(v, 0))
                    return std::nullopt;
                SkipWs();
                if (m_p != m_t.size())
                    return std::nullopt;
                return v;
            }

        private:
            void SkipWs()
            {
                while (m_p < m_t.size() && (m_t[m_p] == ' ' || m_t[m_p] == '\t' || m_t[m_p] == '\r' || m_t[m_p] == '\n'))
                    ++m_p;
            }

            bool Literal(std::string_view lit)
            {
                if (m_t.substr(m_p, lit.size()) != lit)
                    return false;
                m_p += lit.size();
                return true;
            }

            bool ParseValue(Value& out, int depth)
            {
                if (depth > MaxDepth)
                    return false;
                SkipWs();
                if (m_p >= m_t.size())
                    return false;
                const char c = m_t[m_p];
                if (c == '{')
                    return ParseObject(out, depth);
                if (c == '[')
                    return ParseArray(out, depth);
                if (c == '"')
                {
                    std::string s;
                    if (!ParseString(s))
                        return false;
                    out = Value(std::move(s));
                    return true;
                }
                if (c == 't')
                {
                    out = Value(true);
                    return Literal("true");
                }
                if (c == 'f')
                {
                    out = Value(false);
                    return Literal("false");
                }
                if (c == 'n')
                {
                    out = Value();
                    return Literal("null");
                }
                return ParseNumber(out);
            }

            bool ParseObject(Value& out, int depth)
            {
                ++m_p; // {
                Object obj;
                SkipWs();
                if (m_p < m_t.size() && m_t[m_p] == '}')
                {
                    ++m_p;
                    out = Value(std::move(obj));
                    return true;
                }
                for (;;)
                {
                    SkipWs();
                    if (m_p >= m_t.size() || m_t[m_p] != '"')
                        return false;
                    std::string key;
                    if (!ParseString(key))
                        return false;
                    SkipWs();
                    if (m_p >= m_t.size() || m_t[m_p] != ':')
                        return false;
                    ++m_p;
                    Value v;
                    if (!ParseValue(v, depth + 1))
                        return false;
                    // Duplicate keys: last one wins.
                    bool replaced = false;
                    for (auto& [k, existing] : obj)
                    {
                        if (k == key)
                        {
                            existing = std::move(v);
                            replaced = true;
                            break;
                        }
                    }
                    if (!replaced)
                        obj.emplace_back(std::move(key), std::move(v));
                    SkipWs();
                    if (m_p >= m_t.size())
                        return false;
                    if (m_t[m_p] == ',')
                    {
                        ++m_p;
                        continue;
                    }
                    if (m_t[m_p] == '}')
                    {
                        ++m_p;
                        out = Value(std::move(obj));
                        return true;
                    }
                    return false;
                }
            }

            bool ParseArray(Value& out, int depth)
            {
                ++m_p; // [
                Array arr;
                SkipWs();
                if (m_p < m_t.size() && m_t[m_p] == ']')
                {
                    ++m_p;
                    out = Value(std::move(arr));
                    return true;
                }
                for (;;)
                {
                    Value v;
                    if (!ParseValue(v, depth + 1))
                        return false;
                    arr.push_back(std::move(v));
                    SkipWs();
                    if (m_p >= m_t.size())
                        return false;
                    if (m_t[m_p] == ',')
                    {
                        ++m_p;
                        continue;
                    }
                    if (m_t[m_p] == ']')
                    {
                        ++m_p;
                        out = Value(std::move(arr));
                        return true;
                    }
                    return false;
                }
            }

            static void AppendUtf8(std::string& s, uint32_t cp)
            {
                if (cp < 0x80)
                {
                    s.push_back(static_cast<char>(cp));
                }
                else if (cp < 0x800)
                {
                    s.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                    s.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                }
                else if (cp < 0x10000)
                {
                    s.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                    s.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                    s.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                }
                else
                {
                    s.push_back(static_cast<char>(0xF0 | (cp >> 18)));
                    s.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
                    s.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                    s.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                }
            }

            bool Hex4(uint32_t& v)
            {
                if (m_p + 4 > m_t.size())
                    return false;
                v = 0;
                for (int i = 0; i < 4; ++i)
                {
                    const char c = m_t[m_p++];
                    v <<= 4;
                    if (c >= '0' && c <= '9')
                        v |= static_cast<uint32_t>(c - '0');
                    else if (c >= 'a' && c <= 'f')
                        v |= static_cast<uint32_t>(c - 'a' + 10);
                    else if (c >= 'A' && c <= 'F')
                        v |= static_cast<uint32_t>(c - 'A' + 10);
                    else
                        return false;
                }
                return true;
            }

            bool ParseString(std::string& out)
            {
                ++m_p; // "
                while (m_p < m_t.size())
                {
                    const char c = m_t[m_p++];
                    if (c == '"')
                        return true;
                    if (static_cast<unsigned char>(c) < 0x20)
                        return false;
                    if (c != '\\')
                    {
                        out.push_back(c);
                        continue;
                    }
                    if (m_p >= m_t.size())
                        return false;
                    const char e = m_t[m_p++];
                    switch (e)
                    {
                    case '"':
                        out.push_back('"');
                        break;
                    case '\\':
                        out.push_back('\\');
                        break;
                    case '/':
                        out.push_back('/');
                        break;
                    case 'b':
                        out.push_back('\b');
                        break;
                    case 'f':
                        out.push_back('\f');
                        break;
                    case 'n':
                        out.push_back('\n');
                        break;
                    case 'r':
                        out.push_back('\r');
                        break;
                    case 't':
                        out.push_back('\t');
                        break;
                    case 'u':
                    {
                        uint32_t cp = 0;
                        if (!Hex4(cp))
                            return false;
                        if (cp >= 0xD800 && cp <= 0xDBFF)
                        {
                            uint32_t lo = 0;
                            if (m_p + 2 <= m_t.size() && m_t[m_p] == '\\' && m_t[m_p + 1] == 'u')
                            {
                                m_p += 2;
                                if (!Hex4(lo) || lo < 0xDC00 || lo > 0xDFFF)
                                    return false;
                                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            }
                            else
                            {
                                cp = 0xFFFD;
                            }
                        }
                        else if (cp >= 0xDC00 && cp <= 0xDFFF)
                        {
                            cp = 0xFFFD;
                        }
                        AppendUtf8(out, cp);
                        break;
                    }
                    default:
                        return false;
                    }
                }
                return false;
            }

            bool ParseNumber(Value& out)
            {
                const size_t start = m_p;
                if (m_p < m_t.size() && m_t[m_p] == '-')
                    ++m_p;
                if (m_p >= m_t.size() || !(m_t[m_p] >= '0' && m_t[m_p] <= '9'))
                    return false;
                bool isInt = true;
                while (m_p < m_t.size())
                {
                    const char c = m_t[m_p];
                    if (c >= '0' && c <= '9')
                        ++m_p;
                    else if (c == '.' || c == 'e' || c == 'E' || c == '+' || (c == '-' && m_p > start))
                    {
                        isInt = false;
                        ++m_p;
                    }
                    else
                        break;
                }
                const std::string_view text = m_t.substr(start, m_p - start);
                if (isInt)
                {
                    int64_t v = 0;
                    auto r = std::from_chars(text.data(), text.data() + text.size(), v);
                    if (r.ec == std::errc{} && r.ptr == text.data() + text.size())
                    {
                        out = Value(v);
                        return true;
                    }
                }
                double d = 0;
                auto r = std::from_chars(text.data(), text.data() + text.size(), d);
                if (r.ec != std::errc{} || r.ptr != text.data() + text.size())
                    return false;
                out = Value(d);
                return true;
            }

            std::string_view m_t;
            size_t m_p = 0;
        };

        void EscapeString(std::string& out, const std::string& s)
        {
            out.push_back('"');
            for (char ch : s)
            {
                const auto c = static_cast<unsigned char>(ch);
                switch (c)
                {
                case '"':
                    out += "\\\"";
                    break;
                case '\\':
                    out += "\\\\";
                    break;
                case '\n':
                    out += "\\n";
                    break;
                case '\r':
                    out += "\\r";
                    break;
                case '\t':
                    out += "\\t";
                    break;
                case '\b':
                    out += "\\b";
                    break;
                case '\f':
                    out += "\\f";
                    break;
                default:
                    if (c < 0x20)
                    {
                        char buf[8]{};
                        std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                        out += buf;
                    }
                    else
                    {
                        out.push_back(ch);
                    }
                }
            }
            out.push_back('"');
        }

        void Write(std::string& out, const Value& v, bool pretty, int indent)
        {
            auto newline = [&](int level) {
                if (!pretty)
                    return;
                out.push_back('\n');
                out.append(static_cast<size_t>(level) * 2, ' ');
            };
            switch (v.GetKind())
            {
            case Kind::Null:
                out += "null";
                break;
            case Kind::Bool:
                out += v.AsBool() ? "true" : "false";
                break;
            case Kind::Number:
            {
                char buf[64]{};
                std::to_chars_result r{};
                if (auto i = v.AsInt())
                    r = std::to_chars(buf, buf + sizeof(buf), *i);
                else if (std::isfinite(v.AsDouble()))
                    r = std::to_chars(buf, buf + sizeof(buf), v.AsDouble());
                else
                    r = std::to_chars(buf, buf + sizeof(buf), 0);
                out.append(buf, r.ptr);
                break;
            }
            case Kind::String:
                EscapeString(out, v.AsString());
                break;
            case Kind::Array:
            {
                out.push_back('[');
                const auto& a = v.AsArray();
                for (size_t i = 0; i < a.size(); ++i)
                {
                    if (i)
                        out.push_back(',');
                    newline(indent + 1);
                    Write(out, a[i], pretty, indent + 1);
                }
                if (!a.empty())
                    newline(indent);
                out.push_back(']');
                break;
            }
            case Kind::Object:
            {
                out.push_back('{');
                const auto& o = v.AsObject();
                for (size_t i = 0; i < o.size(); ++i)
                {
                    if (i)
                        out.push_back(',');
                    newline(indent + 1);
                    EscapeString(out, o[i].first);
                    out += pretty ? ": " : ":";
                    Write(out, o[i].second, pretty, indent + 1);
                }
                if (!o.empty())
                    newline(indent);
                out.push_back('}');
                break;
            }
            }
        }
    }

    std::optional<Value> Parse(std::string_view text)
    {
        Parser p(text);
        return p.ParseDocument();
    }

    std::string Serialize(const Value& v, bool pretty)
    {
        std::string out;
        Write(out, v, pretty, 0);
        return out;
    }
}
