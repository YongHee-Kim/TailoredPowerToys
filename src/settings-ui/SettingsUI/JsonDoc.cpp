#include "JsonDoc.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <charconv>
#include <cmath>
#include <limits>
#include <system_error>

namespace SettingsGui
{
    namespace
    {
        constexpr int kMaxJsonNestingDepth = 128;

        void AppendUtf8CodePoint(std::string& out, uint32_t codePoint)
        {
            if (codePoint <= 0x7FU)
            {
                out.push_back(static_cast<char>(codePoint));
            }
            else if (codePoint <= 0x7FFU)
            {
                out.push_back(static_cast<char>(0xC0U | (codePoint >> 6)));
                out.push_back(static_cast<char>(0x80U | (codePoint & 0x3FU)));
            }
            else if (codePoint <= 0xFFFFU)
            {
                out.push_back(static_cast<char>(0xE0U | (codePoint >> 12)));
                out.push_back(static_cast<char>(0x80U | ((codePoint >> 6) & 0x3FU)));
                out.push_back(static_cast<char>(0x80U | (codePoint & 0x3FU)));
            }
            else
            {
                out.push_back(static_cast<char>(0xF0U | (codePoint >> 18)));
                out.push_back(static_cast<char>(0x80U | ((codePoint >> 12) & 0x3FU)));
                out.push_back(static_cast<char>(0x80U | ((codePoint >> 6) & 0x3FU)));
                out.push_back(static_cast<char>(0x80U | (codePoint & 0x3FU)));
            }
        }

        class JsonParser final
        {
        public:
            explicit JsonParser(std::string_view input) noexcept :
                m_input(input)
            {
            }

            bool ParseDocument(JsonValue& outRoot)
            {
                SkipWhitespace();
                if (!ParseValue(outRoot, 0))
                {
                    return false;
                }
                SkipWhitespace();
                return m_pos == m_input.size();
            }

        private:
            static constexpr bool IsWhitespace(char ch) noexcept
            {
                return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
            }

            static constexpr bool IsDigit(char ch) noexcept
            {
                return ch >= '0' && ch <= '9';
            }

            static constexpr int HexDigitValue(char ch) noexcept
            {
                if (ch >= '0' && ch <= '9')
                {
                    return ch - '0';
                }
                if (ch >= 'a' && ch <= 'f')
                {
                    return 10 + (ch - 'a');
                }
                if (ch >= 'A' && ch <= 'F')
                {
                    return 10 + (ch - 'A');
                }
                return -1;
            }

            bool AtEnd() const noexcept
            {
                return m_pos >= m_input.size();
            }

            char Peek() const noexcept
            {
                return m_input[m_pos];
            }

            void SkipWhitespace() noexcept
            {
                while (!AtEnd() && IsWhitespace(Peek()))
                {
                    ++m_pos;
                }
            }

            bool ConsumeLiteral(std::string_view literal) noexcept
            {
                if (m_input.substr(m_pos, literal.size()) != literal)
                {
                    return false;
                }
                m_pos += literal.size();
                return true;
            }

            bool ParseHex4(uint16_t& outValue) noexcept
            {
                if (m_input.size() - m_pos < 4)
                {
                    return false;
                }
                uint16_t value = 0;
                for (int i = 0; i < 4; ++i)
                {
                    const int digit = HexDigitValue(m_input[m_pos + static_cast<size_t>(i)]);
                    if (digit < 0)
                    {
                        return false;
                    }
                    value = static_cast<uint16_t>((value << 4) | static_cast<uint16_t>(digit));
                }
                m_pos += 4;
                outValue = value;
                return true;
            }

            bool ParseString(std::string& outString)
            {
                if (AtEnd() || Peek() != '"')
                {
                    return false;
                }
                ++m_pos;
                outString.clear();

                while (!AtEnd())
                {
                    const unsigned char uch = static_cast<unsigned char>(Peek());
                    if (uch == '"')
                    {
                        ++m_pos;
                        return true;
                    }
                    if (uch < 0x20U)
                    {
                        return false;
                    }
                    if (uch != '\\')
                    {
                        outString.push_back(static_cast<char>(uch));
                        ++m_pos;
                        continue;
                    }

                    ++m_pos;
                    if (AtEnd())
                    {
                        return false;
                    }
                    const char esc = Peek();
                    ++m_pos;
                    switch (esc)
                    {
                    case '"':
                        outString.push_back('"');
                        break;
                    case '\\':
                        outString.push_back('\\');
                        break;
                    case '/':
                        outString.push_back('/');
                        break;
                    case 'b':
                        outString.push_back('\b');
                        break;
                    case 'f':
                        outString.push_back('\f');
                        break;
                    case 'n':
                        outString.push_back('\n');
                        break;
                    case 'r':
                        outString.push_back('\r');
                        break;
                    case 't':
                        outString.push_back('\t');
                        break;
                    case 'u':
                    {
                        uint16_t codeUnit = 0;
                        if (!ParseHex4(codeUnit))
                        {
                            return false;
                        }
                        if (codeUnit >= 0xD800U && codeUnit <= 0xDBFFU)
                        {
                            if (m_input.size() - m_pos < 2 || m_input[m_pos] != '\\' || m_input[m_pos + 1] != 'u')
                            {
                                return false;
                            }
                            m_pos += 2;
                            uint16_t low = 0;
                            if (!ParseHex4(low) || low < 0xDC00U || low > 0xDFFFU)
                            {
                                return false;
                            }
                            const uint32_t scalar = 0x10000U +
                                ((static_cast<uint32_t>(codeUnit) - 0xD800U) << 10) +
                                (static_cast<uint32_t>(low) - 0xDC00U);
                            AppendUtf8CodePoint(outString, scalar);
                        }
                        else if (codeUnit >= 0xDC00U && codeUnit <= 0xDFFFU)
                        {
                            return false;
                        }
                        else
                        {
                            AppendUtf8CodePoint(outString, codeUnit);
                        }
                        break;
                    }
                    default:
                        return false;
                    }
                }

                return false;
            }

            bool ParseNumber(std::string& outRaw)
            {
                const size_t start = m_pos;
                if (!AtEnd() && Peek() == '-')
                {
                    ++m_pos;
                }
                if (AtEnd())
                {
                    return false;
                }
                if (Peek() == '0')
                {
                    ++m_pos;
                }
                else if (Peek() >= '1' && Peek() <= '9')
                {
                    while (!AtEnd() && IsDigit(Peek()))
                    {
                        ++m_pos;
                    }
                }
                else
                {
                    return false;
                }

                if (!AtEnd() && Peek() == '.')
                {
                    ++m_pos;
                    if (AtEnd() || !IsDigit(Peek()))
                    {
                        return false;
                    }
                    while (!AtEnd() && IsDigit(Peek()))
                    {
                        ++m_pos;
                    }
                }

                if (!AtEnd() && (Peek() == 'e' || Peek() == 'E'))
                {
                    ++m_pos;
                    if (!AtEnd() && (Peek() == '+' || Peek() == '-'))
                    {
                        ++m_pos;
                    }
                    if (AtEnd() || !IsDigit(Peek()))
                    {
                        return false;
                    }
                    while (!AtEnd() && IsDigit(Peek()))
                    {
                        ++m_pos;
                    }
                }

                outRaw.assign(m_input.substr(start, m_pos - start));
                return true;
            }

            bool ParseArray(JsonValue& outArray, int depth)
            {
                if (depth >= kMaxJsonNestingDepth || AtEnd() || Peek() != '[')
                {
                    return false;
                }
                ++m_pos;
                outArray = JsonValue::MakeArray();
                SkipWhitespace();
                if (!AtEnd() && Peek() == ']')
                {
                    ++m_pos;
                    return true;
                }

                for (;;)
                {
                    SkipWhitespace();
                    JsonValue item;
                    if (!ParseValue(item, depth + 1))
                    {
                        return false;
                    }
                    outArray.arrayValue.push_back(std::move(item));
                    SkipWhitespace();
                    if (AtEnd())
                    {
                        return false;
                    }
                    if (Peek() == ']')
                    {
                        ++m_pos;
                        return true;
                    }
                    if (Peek() != ',')
                    {
                        return false;
                    }
                    ++m_pos;
                }
            }

            bool ParseObject(JsonValue& outObject, int depth)
            {
                if (depth >= kMaxJsonNestingDepth || AtEnd() || Peek() != '{')
                {
                    return false;
                }
                ++m_pos;
                outObject = JsonValue::MakeObject();
                SkipWhitespace();
                if (!AtEnd() && Peek() == '}')
                {
                    ++m_pos;
                    return true;
                }

                for (;;)
                {
                    SkipWhitespace();
                    std::string key;
                    if (!ParseString(key))
                    {
                        return false;
                    }
                    SkipWhitespace();
                    if (AtEnd() || Peek() != ':')
                    {
                        return false;
                    }
                    ++m_pos;
                    SkipWhitespace();
                    JsonValue value;
                    if (!ParseValue(value, depth + 1))
                    {
                        return false;
                    }
                    outObject.objectValue.emplace_back(std::move(key), std::move(value));
                    SkipWhitespace();
                    if (AtEnd())
                    {
                        return false;
                    }
                    if (Peek() == '}')
                    {
                        ++m_pos;
                        return true;
                    }
                    if (Peek() != ',')
                    {
                        return false;
                    }
                    ++m_pos;
                }
            }

            bool ParseValue(JsonValue& outValue, int depth)
            {
                if (AtEnd())
                {
                    return false;
                }

                switch (Peek())
                {
                case 'n':
                    if (!ConsumeLiteral("null"))
                    {
                        return false;
                    }
                    outValue = JsonValue::MakeNull();
                    return true;
                case 't':
                    if (!ConsumeLiteral("true"))
                    {
                        return false;
                    }
                    outValue = JsonValue::MakeBool(true);
                    return true;
                case 'f':
                    if (!ConsumeLiteral("false"))
                    {
                        return false;
                    }
                    outValue = JsonValue::MakeBool(false);
                    return true;
                case '"':
                {
                    std::string str;
                    if (!ParseString(str))
                    {
                        return false;
                    }
                    outValue = JsonValue::MakeString(std::move(str));
                    return true;
                }
                case '[':
                    return ParseArray(outValue, depth);
                case '{':
                    return ParseObject(outValue, depth);
                default:
                    if (Peek() == '-' || IsDigit(Peek()))
                    {
                        std::string raw;
                        if (!ParseNumber(raw))
                        {
                            return false;
                        }
                        outValue = JsonValue::MakeNumber(std::move(raw));
                        return true;
                    }
                    return false;
                }
            }

            std::string_view m_input;
            size_t m_pos = 0;
        };

        void AppendEscapedJsonString(std::string& out, std::string_view value)
        {
            static constexpr char kHexDigits[] = "0123456789abcdef";
            out.push_back('"');
            for (const char ch : value)
            {
                const unsigned char uch = static_cast<unsigned char>(ch);
                switch (uch)
                {
                case '"':
                    out.append("\\\"");
                    break;
                case '\\':
                    out.append("\\\\");
                    break;
                case '\b':
                    out.append("\\b");
                    break;
                case '\f':
                    out.append("\\f");
                    break;
                case '\n':
                    out.append("\\n");
                    break;
                case '\r':
                    out.append("\\r");
                    break;
                case '\t':
                    out.append("\\t");
                    break;
                default:
                    if (uch < 0x20U)
                    {
                        out.append("\\u00");
                        out.push_back(kHexDigits[(uch >> 4) & 0x0FU]);
                        out.push_back(kHexDigits[uch & 0x0FU]);
                    }
                    else
                    {
                        out.push_back(ch);
                    }
                    break;
                }
            }
            out.push_back('"');
        }

        void AppendIndent(std::string& out, int indentLevel)
        {
            out.append(static_cast<size_t>(indentLevel) * 2U, ' ');
        }

        void SerializeJsonValue(std::string& out, const JsonValue& value, int indentLevel)
        {
            switch (value.type)
            {
            case JsonType::Null:
                out.append("null");
                break;
            case JsonType::Bool:
                out.append(value.boolValue ? "true" : "false");
                break;
            case JsonType::Number:
                out.append(value.rawNumber);
                break;
            case JsonType::String:
                AppendEscapedJsonString(out, value.stringValue);
                break;
            case JsonType::Array:
                if (value.arrayValue.empty())
                {
                    out.append("[]");
                    break;
                }
                out.append("[\n");
                for (size_t i = 0; i < value.arrayValue.size(); ++i)
                {
                    AppendIndent(out, indentLevel + 1);
                    SerializeJsonValue(out, value.arrayValue[i], indentLevel + 1);
                    if (i + 1 < value.arrayValue.size())
                    {
                        out.push_back(',');
                    }
                    out.push_back('\n');
                }
                AppendIndent(out, indentLevel);
                out.push_back(']');
                break;
            case JsonType::Object:
                if (value.objectValue.empty())
                {
                    out.append("{}");
                    break;
                }
                out.append("{\n");
                for (size_t i = 0; i < value.objectValue.size(); ++i)
                {
                    AppendIndent(out, indentLevel + 1);
                    AppendEscapedJsonString(out, value.objectValue[i].first);
                    out.append(": ");
                    SerializeJsonValue(out, value.objectValue[i].second, indentLevel + 1);
                    if (i + 1 < value.objectValue.size())
                    {
                        out.push_back(',');
                    }
                    out.push_back('\n');
                }
                AppendIndent(out, indentLevel);
                out.push_back('}');
                break;
            }
        }
    }

    JsonValue JsonValue::MakeNull() noexcept
    {
        return JsonValue{};
    }

    JsonValue JsonValue::MakeBool(bool value) noexcept
    {
        JsonValue v;
        v.type = JsonType::Bool;
        v.boolValue = value;
        return v;
    }

    JsonValue JsonValue::MakeNumber(std::string raw)
    {
        JsonValue v;
        v.type = JsonType::Number;
        v.rawNumber = std::move(raw);
        return v;
    }

    JsonValue JsonValue::MakeInt(int64_t value)
    {
        char buffer[32]{};
        const auto [ptr, ec] = std::to_chars(buffer, buffer + sizeof(buffer), value);
        if (ec != std::errc{})
        {
            return MakeNumber("0");
        }
        return MakeNumber(std::string(buffer, ptr));
    }

    JsonValue JsonValue::MakeDouble(double value)
    {
        if (!std::isfinite(value))
        {
            return MakeNumber("0");
        }
        char buffer[64]{};
        const auto [ptr, ec] = std::to_chars(buffer, buffer + sizeof(buffer), value);
        if (ec != std::errc{})
        {
            return MakeNumber("0");
        }
        return MakeNumber(std::string(buffer, ptr));
    }

    JsonValue JsonValue::MakeString(std::string str)
    {
        JsonValue v;
        v.type = JsonType::String;
        v.stringValue = std::move(str);
        return v;
    }

    JsonValue JsonValue::MakeArray() noexcept
    {
        JsonValue v;
        v.type = JsonType::Array;
        return v;
    }

    JsonValue JsonValue::MakeObject() noexcept
    {
        JsonValue v;
        v.type = JsonType::Object;
        return v;
    }

    const JsonValue* JsonValue::FindObjectField(std::string_view key) const noexcept
    {
        if (type != JsonType::Object)
        {
            return nullptr;
        }
        for (auto it = objectValue.rbegin(); it != objectValue.rend(); ++it)
        {
            if (it->first == key)
            {
                return &it->second;
            }
        }
        return nullptr;
    }

    JsonValue* JsonValue::FindOrCreateObjectField(std::string_view key)
    {
        if (type != JsonType::Object)
        {
            return nullptr;
        }

        JsonValue* found = nullptr;
        for (auto it = objectValue.begin(); it != objectValue.end();)
        {
            if (it->first == key)
            {
                if (found == nullptr)
                {
                    found = &it->second;
                    ++it;
                }
                else
                {
                    // Collapse duplicate keys while preserving the first slot's ordering.
                    *found = std::move(it->second);
                    it = objectValue.erase(it);
                }
            }
            else
            {
                ++it;
            }
        }

        if (found != nullptr)
        {
            return found;
        }

        objectValue.emplace_back(std::string(key), JsonValue::MakeNull());
        return &objectValue.back().second;
    }

    void JsonValue::SetObjectField(std::string_view key, JsonValue val)
    {
        if (type != JsonType::Object)
        {
            *this = JsonValue::MakeObject();
        }
        if (JsonValue* field = FindOrCreateObjectField(key); field != nullptr)
        {
            *field = std::move(val);
        }
    }

    const JsonValue* JsonValue::FindAtPath(std::initializer_list<std::string_view> path) const noexcept
    {
        const JsonValue* current = this;
        for (const std::string_view segment : path)
        {
            if (current == nullptr)
            {
                return nullptr;
            }
            current = current->FindObjectField(segment);
        }
        return current;
    }

    void JsonValue::SetAtPath(std::initializer_list<std::string_view> path, JsonValue val)
    {
        if (path.size() == 0)
        {
            *this = std::move(val);
            return;
        }

        if (type != JsonType::Object)
        {
            *this = JsonValue::MakeObject();
        }

        JsonValue* current = this;
        const size_t lastIndex = path.size() - 1;
        size_t index = 0;
        for (const std::string_view segment : path)
        {
            if (index == lastIndex)
            {
                current->SetObjectField(segment, std::move(val));
                return;
            }

            JsonValue* next = current->FindOrCreateObjectField(segment);
            if (next == nullptr)
            {
                return;
            }
            if (next->type != JsonType::Object)
            {
                *next = JsonValue::MakeObject();
            }
            current = next;
            ++index;
        }
    }

    bool JsonValue::TryGetBool(bool& outValue) const noexcept
    {
        if (type != JsonType::Bool)
        {
            return false;
        }
        outValue = boolValue;
        return true;
    }

    bool JsonValue::TryGetInt64(int64_t& outValue) const noexcept
    {
        if (type != JsonType::Number || rawNumber.empty())
        {
            return false;
        }
        int64_t parsed = 0;
        const char* begin = rawNumber.data();
        const char* end = rawNumber.data() + rawNumber.size();
        const auto [ptr, ec] = std::from_chars(begin, end, parsed);
        if (ec != std::errc{} || ptr != end)
        {
            return false;
        }
        outValue = parsed;
        return true;
    }

    bool JsonValue::TryGetDouble(double& outValue) const noexcept
    {
        if (type != JsonType::Number || rawNumber.empty())
        {
            return false;
        }
        double parsed = 0.0;
        const char* begin = rawNumber.data();
        const char* end = rawNumber.data() + rawNumber.size();
        const auto [ptr, ec] = std::from_chars(begin, end, parsed);
        if (ec != std::errc{} || ptr != end || !std::isfinite(parsed))
        {
            return false;
        }
        outValue = parsed;
        return true;
    }

    bool JsonValue::TryGetString(std::string& outValue) const
    {
        if (type != JsonType::String)
        {
            return false;
        }
        outValue = stringValue;
        return true;
    }

    std::string_view StripUtf8Bom(std::string_view input) noexcept
    {
        if (input.size() >= 3 &&
            static_cast<unsigned char>(input[0]) == 0xEFU &&
            static_cast<unsigned char>(input[1]) == 0xBBU &&
            static_cast<unsigned char>(input[2]) == 0xBFU)
        {
            return input.substr(3);
        }
        return input;
    }

    bool ParseJsonDocument(std::string_view utf8Json, JsonValue& outRoot)
    {
        const std::string_view jsonText = StripUtf8Bom(utf8Json);
        if (jsonText.empty())
        {
            outRoot = JsonValue::MakeNull();
            return false;
        }

        JsonValue parsed;
        JsonParser parser(jsonText);
        if (!parser.ParseDocument(parsed))
        {
            outRoot = JsonValue::MakeNull();
            return false;
        }

        outRoot = std::move(parsed);
        return true;
    }

    std::string SerializeJsonDocument(const JsonValue& root)
    {
        std::string output;
        output.reserve(256U);
        SerializeJsonValue(output, root, 0);
        output.push_back('\n');
        return output;
    }

    std::string WideToUtf8(std::wstring_view wide)
    {
        if (wide.empty() || wide.size() > static_cast<size_t>(std::numeric_limits<int>::max()))
        {
            return {};
        }

        const int inputLen = static_cast<int>(wide.size());
        const int requiredBytes = WideCharToMultiByte(CP_UTF8, 0, wide.data(), inputLen, nullptr, 0, nullptr, nullptr);
        if (requiredBytes <= 0)
        {
            return {};
        }

        std::string result(static_cast<size_t>(requiredBytes), '\0');
        const int written = WideCharToMultiByte(CP_UTF8, 0, wide.data(), inputLen, result.data(), requiredBytes, nullptr, nullptr);
        if (written <= 0)
        {
            return {};
        }
        result.resize(static_cast<size_t>(written));
        return result;
    }

    std::wstring Utf8ToWide(std::string_view utf8)
    {
        if (utf8.empty() || utf8.size() > static_cast<size_t>(std::numeric_limits<int>::max()))
        {
            return {};
        }

        const int inputLen = static_cast<int>(utf8.size());
        const int requiredChars = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), inputLen, nullptr, 0);
        if (requiredChars <= 0)
        {
            return {};
        }

        std::wstring result(static_cast<size_t>(requiredChars), L'\0');
        const int written = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), inputLen, result.data(), requiredChars);
        if (written <= 0)
        {
            return {};
        }
        result.resize(static_cast<size_t>(written));
        return result;
    }
}
