// Copyright (c) Microsoft Corporation
// The Microsoft Corporation licenses this file to you under the MIT license.
// See the LICENSE file in the project root for more information.

#include "PowerDisplaySettings.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <ShlObj.h>
#include <common/SettingsAPI/settings_root.h>
#include <wil/resource.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <limits>
#include <variant>

namespace PowerDisplayCore
{
    namespace
    {
        constexpr size_t kMaxJsonNestingDepth = 128;
        constexpr size_t kMaxSettingsFileBytes = 4 * 1024 * 1024;
        constexpr int kMinRefreshDelay = 1;
        constexpr int kMaxRefreshDelay = 30;
        constexpr int kMinWheelIncrement = 1;
        constexpr int kMaxWheelIncrement = 25;
        constexpr int kMinWheelMode = 0;
        constexpr int kMaxWheelMode = 3;

        struct JsonValue;
        using JsonArray = std::vector<JsonValue>;
        using JsonObject = std::vector<std::pair<std::string, JsonValue>>;

        struct JsonValue
        {
            using Storage = std::variant<std::nullptr_t, bool, int64_t, double, std::string, JsonArray, JsonObject>;
            Storage data = nullptr;

            JsonValue() noexcept = default;
            JsonValue(std::nullptr_t) noexcept : data(nullptr) {}
            JsonValue(bool value) noexcept : data(value) {}
            JsonValue(int64_t value) noexcept : data(value) {}
            JsonValue(double value) noexcept : data(value) {}
            JsonValue(std::string value) noexcept : data(std::move(value)) {}
            JsonValue(JsonArray value) noexcept : data(std::move(value)) {}
            JsonValue(JsonObject value) noexcept : data(std::move(value)) {}

            bool IsNull() const noexcept { return std::holds_alternative<std::nullptr_t>(data); }
            bool IsBool() const noexcept { return std::holds_alternative<bool>(data); }
            bool IsInt() const noexcept { return std::holds_alternative<int64_t>(data); }
            bool IsDouble() const noexcept { return std::holds_alternative<double>(data); }
            bool IsNumber() const noexcept { return IsInt() || IsDouble(); }
            bool IsString() const noexcept { return std::holds_alternative<std::string>(data); }
            bool IsArray() const noexcept { return std::holds_alternative<JsonArray>(data); }
            bool IsObject() const noexcept { return std::holds_alternative<JsonObject>(data); }

            const bool* AsBool() const noexcept { return std::get_if<bool>(&data); }
            const std::string* AsString() const noexcept { return std::get_if<std::string>(&data); }
            const JsonArray* AsArray() const noexcept { return std::get_if<JsonArray>(&data); }
            const JsonObject* AsObject() const noexcept { return std::get_if<JsonObject>(&data); }
            JsonObject* AsObjectMutable() noexcept { return std::get_if<JsonObject>(&data); }

            std::optional<int64_t> AsInt64() const noexcept
            {
                if (const auto* i = std::get_if<int64_t>(&data))
                {
                    return *i;
                }
                if (const auto* d = std::get_if<double>(&data))
                {
                    if (!std::isfinite(*d))
                    {
                        return std::nullopt;
                    }
                    const double rounded = std::round(*d);
                    if (rounded < static_cast<double>(std::numeric_limits<int64_t>::min()) ||
                        rounded >= 9223372036854775808.0)
                    {
                        return std::nullopt;
                    }
                    return static_cast<int64_t>(rounded);
                }
                return std::nullopt;
            }
        };

        const JsonValue* FindObjectMember(const JsonObject& obj, std::string_view key) noexcept
        {
            for (const auto& [k, v] : obj)
            {
                if (k == key)
                {
                    return &v;
                }
            }
            return nullptr;
        }

        JsonValue* FindObjectMemberMutable(JsonObject& obj, std::string_view key) noexcept
        {
            for (auto& [k, v] : obj)
            {
                if (k == key)
                {
                    return &v;
                }
            }
            return nullptr;
        }

        void SetObjectMember(JsonObject& obj, std::string_view key, JsonValue value)
        {
            if (auto* existing = FindObjectMemberMutable(obj, key))
            {
                *existing = std::move(value);
                return;
            }
            obj.emplace_back(std::string{ key }, std::move(value));
        }

        const JsonValue* UnwrapValueProperty(const JsonValue* node) noexcept
        {
            if (node == nullptr)
            {
                return nullptr;
            }
            if (const auto* obj = node->AsObject())
            {
                if (const auto* inner = FindObjectMember(*obj, "value"))
                {
                    return inner;
                }
            }
            return node;
        }

        std::wstring Utf8ToWide(std::string_view utf8)
        {
            if (utf8.empty())
            {
                return {};
            }
            if (utf8.size() > static_cast<size_t>(std::numeric_limits<int>::max()))
            {
                return {};
            }

            const int required = MultiByteToWideChar(
                CP_UTF8,
                MB_ERR_INVALID_CHARS,
                utf8.data(),
                static_cast<int>(utf8.size()),
                nullptr,
                0);
            if (required <= 0)
            {
                return {};
            }

            std::wstring wide(static_cast<size_t>(required), L'\0');
            const int converted = MultiByteToWideChar(
                CP_UTF8,
                MB_ERR_INVALID_CHARS,
                utf8.data(),
                static_cast<int>(utf8.size()),
                wide.data(),
                required);
            if (converted <= 0)
            {
                return {};
            }
            return wide;
        }

        std::string WideToUtf8(std::wstring_view wide)
        {
            if (wide.empty())
            {
                return {};
            }
            if (wide.size() > static_cast<size_t>(std::numeric_limits<int>::max()))
            {
                return {};
            }

            const int required = WideCharToMultiByte(
                CP_UTF8,
                WC_ERR_INVALID_CHARS,
                wide.data(),
                static_cast<int>(wide.size()),
                nullptr,
                0,
                nullptr,
                nullptr);
            if (required <= 0)
            {
                return {};
            }

            std::string utf8(static_cast<size_t>(required), '\0');
            const int converted = WideCharToMultiByte(
                CP_UTF8,
                WC_ERR_INVALID_CHARS,
                wide.data(),
                static_cast<int>(wide.size()),
                utf8.data(),
                required,
                nullptr,
                nullptr);
            if (converted <= 0)
            {
                return {};
            }
            return utf8;
        }

        void AppendUtf8CodePoint(std::string& out, uint32_t codePoint)
        {
            if (codePoint <= 0x7FU)
            {
                out.push_back(static_cast<char>(codePoint));
            }
            else if (codePoint <= 0x7FFU)
            {
                out.push_back(static_cast<char>(0xC0U | (codePoint >> 6U)));
                out.push_back(static_cast<char>(0x80U | (codePoint & 0x3FU)));
            }
            else if (codePoint <= 0xFFFFU)
            {
                out.push_back(static_cast<char>(0xE0U | (codePoint >> 12U)));
                out.push_back(static_cast<char>(0x80U | ((codePoint >> 6U) & 0x3FU)));
                out.push_back(static_cast<char>(0x80U | (codePoint & 0x3FU)));
            }
            else if (codePoint <= 0x10FFFFU)
            {
                out.push_back(static_cast<char>(0xF0U | (codePoint >> 18U)));
                out.push_back(static_cast<char>(0x80U | ((codePoint >> 12U) & 0x3FU)));
                out.push_back(static_cast<char>(0x80U | ((codePoint >> 6U) & 0x3FU)));
                out.push_back(static_cast<char>(0x80U | (codePoint & 0x3FU)));
            }
        }

        class StrictJsonParser
        {
        public:
            explicit StrictJsonParser(std::string_view input) noexcept
                : m_input(input)
            {
                if (m_input.size() >= 3 &&
                    static_cast<unsigned char>(m_input[0]) == 0xEFU &&
                    static_cast<unsigned char>(m_input[1]) == 0xBBU &&
                    static_cast<unsigned char>(m_input[2]) == 0xBFU)
                {
                    m_pos = 3;
                }
            }

            std::optional<JsonValue> ParseRoot()
            {
                SkipWhitespace();
                auto value = ParseValue(0);
                if (!value.has_value())
                {
                    return std::nullopt;
                }

                SkipWhitespace();
                if (m_pos != m_input.size())
                {
                    return std::nullopt;
                }

                return value;
            }

        private:
            void SkipWhitespace() noexcept
            {
                while (m_pos < m_input.size())
                {
                    const char ch = m_input[m_pos];
                    if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n')
                    {
                        ++m_pos;
                    }
                    else
                    {
                        break;
                    }
                }
            }

            bool ConsumeLiteral(std::string_view literal) noexcept
            {
                if (m_input.substr(m_pos, literal.size()) == literal)
                {
                    m_pos += literal.size();
                    return true;
                }
                return false;
            }

            bool ParseHex4(uint16_t& out) noexcept
            {
                if (m_pos + 4 > m_input.size())
                {
                    return false;
                }

                uint16_t val = 0;
                for (int i = 0; i < 4; ++i)
                {
                    const char ch = m_input[m_pos + static_cast<size_t>(i)];
                    uint16_t digit = 0;
                    if (ch >= '0' && ch <= '9')
                    {
                        digit = static_cast<uint16_t>(ch - '0');
                    }
                    else if (ch >= 'a' && ch <= 'f')
                    {
                        digit = static_cast<uint16_t>(ch - 'a' + 10);
                    }
                    else if (ch >= 'A' && ch <= 'F')
                    {
                        digit = static_cast<uint16_t>(ch - 'A' + 10);
                    }
                    else
                    {
                        return false;
                    }
                    val = static_cast<uint16_t>((val << 4U) | digit);
                }

                m_pos += 4;
                out = val;
                return true;
            }

            std::optional<std::string> ParseString()
            {
                if (m_pos >= m_input.size() || m_input[m_pos] != '"')
                {
                    return std::nullopt;
                }
                ++m_pos;

                std::string result;
                while (m_pos < m_input.size())
                {
                    const char ch = m_input[m_pos++];
                    const auto uch = static_cast<unsigned char>(ch);
                    if (ch == '"')
                    {
                        return result;
                    }
                    if (uch < 0x20U)
                    {
                        return std::nullopt;
                    }
                    if (ch != '\\')
                    {
                        result.push_back(ch);
                        continue;
                    }

                    if (m_pos >= m_input.size())
                    {
                        return std::nullopt;
                    }

                    const char esc = m_input[m_pos++];
                    switch (esc)
                    {
                    case '"':
                        result.push_back('"');
                        break;
                    case '\\':
                        result.push_back('\\');
                        break;
                    case '/':
                        result.push_back('/');
                        break;
                    case 'b':
                        result.push_back('\b');
                        break;
                    case 'f':
                        result.push_back('\f');
                        break;
                    case 'n':
                        result.push_back('\n');
                        break;
                    case 'r':
                        result.push_back('\r');
                        break;
                    case 't':
                        result.push_back('\t');
                        break;
                    case 'u':
                    {
                        uint16_t unit = 0;
                        if (!ParseHex4(unit))
                        {
                            return std::nullopt;
                        }

                        if (unit >= 0xD800U && unit <= 0xDBFFU)
                        {
                            if (m_pos + 2 > m_input.size() || m_input[m_pos] != '\\' || m_input[m_pos + 1] != 'u')
                            {
                                return std::nullopt;
                            }
                            m_pos += 2;
                            uint16_t low = 0;
                            if (!ParseHex4(low) || low < 0xDC00U || low > 0xDFFFU)
                            {
                                return std::nullopt;
                            }
                            const uint32_t codePoint = 0x10000U +
                                ((static_cast<uint32_t>(unit - 0xD800U) << 10U) |
                                 static_cast<uint32_t>(low - 0xDC00U));
                            AppendUtf8CodePoint(result, codePoint);
                        }
                        else if (unit >= 0xDC00U && unit <= 0xDFFFU)
                        {
                            return std::nullopt;
                        }
                        else
                        {
                            AppendUtf8CodePoint(result, unit);
                        }
                        break;
                    }
                    default:
                        return std::nullopt;
                    }
                }

                return std::nullopt;
            }

            std::optional<JsonValue> ParseNumber()
            {
                const size_t start = m_pos;
                bool isFloat = false;

                if (m_pos < m_input.size() && m_input[m_pos] == '-')
                {
                    ++m_pos;
                }
                if (m_pos >= m_input.size())
                {
                    return std::nullopt;
                }

                if (m_input[m_pos] == '0')
                {
                    ++m_pos;
                    if (m_pos < m_input.size() && m_input[m_pos] >= '0' && m_input[m_pos] <= '9')
                    {
                        return std::nullopt;
                    }
                }
                else if (m_input[m_pos] >= '1' && m_input[m_pos] <= '9')
                {
                    while (m_pos < m_input.size() && m_input[m_pos] >= '0' && m_input[m_pos] <= '9')
                    {
                        ++m_pos;
                    }
                }
                else
                {
                    return std::nullopt;
                }

                if (m_pos < m_input.size() && m_input[m_pos] == '.')
                {
                    isFloat = true;
                    ++m_pos;
                    if (m_pos >= m_input.size() || m_input[m_pos] < '0' || m_input[m_pos] > '9')
                    {
                        return std::nullopt;
                    }
                    while (m_pos < m_input.size() && m_input[m_pos] >= '0' && m_input[m_pos] <= '9')
                    {
                        ++m_pos;
                    }
                }

                if (m_pos < m_input.size() && (m_input[m_pos] == 'e' || m_input[m_pos] == 'E'))
                {
                    isFloat = true;
                    ++m_pos;
                    if (m_pos < m_input.size() && (m_input[m_pos] == '+' || m_input[m_pos] == '-'))
                    {
                        ++m_pos;
                    }
                    if (m_pos >= m_input.size() || m_input[m_pos] < '0' || m_input[m_pos] > '9')
                    {
                        return std::nullopt;
                    }
                    while (m_pos < m_input.size() && m_input[m_pos] >= '0' && m_input[m_pos] <= '9')
                    {
                        ++m_pos;
                    }
                }

                const std::string token(m_input.substr(start, m_pos - start));
                if (!isFloat)
                {
                    errno = 0;
                    char* endPtr = nullptr;
                    const long long parsed = std::strtoll(token.c_str(), &endPtr, 10);
                    if (errno == 0 && endPtr == token.c_str() + token.size())
                    {
                        return JsonValue{ static_cast<int64_t>(parsed) };
                    }
                }

                errno = 0;
                char* endPtr = nullptr;
                const double parsedDouble = std::strtod(token.c_str(), &endPtr);
                if (errno == ERANGE || endPtr != token.c_str() + token.size() || !std::isfinite(parsedDouble))
                {
                    return std::nullopt;
                }
                return JsonValue{ parsedDouble };
            }

            std::optional<JsonValue> ParseArray(size_t depth)
            {
                if (depth >= kMaxJsonNestingDepth)
                {
                    return std::nullopt;
                }
                ++m_pos; // '['
                SkipWhitespace();

                JsonArray arr;
                if (m_pos < m_input.size() && m_input[m_pos] == ']')
                {
                    ++m_pos;
                    return JsonValue{ std::move(arr) };
                }

                while (m_pos < m_input.size())
                {
                    SkipWhitespace();
                    auto element = ParseValue(depth + 1);
                    if (!element.has_value())
                    {
                        return std::nullopt;
                    }
                    arr.push_back(std::move(*element));

                    SkipWhitespace();
                    if (m_pos >= m_input.size())
                    {
                        return std::nullopt;
                    }
                    if (m_input[m_pos] == ',')
                    {
                        ++m_pos;
                        continue;
                    }
                    if (m_input[m_pos] == ']')
                    {
                        ++m_pos;
                        return JsonValue{ std::move(arr) };
                    }
                    return std::nullopt;
                }

                return std::nullopt;
            }

            std::optional<JsonValue> ParseObject(size_t depth)
            {
                if (depth >= kMaxJsonNestingDepth)
                {
                    return std::nullopt;
                }
                ++m_pos; // '{'
                SkipWhitespace();

                JsonObject obj;
                if (m_pos < m_input.size() && m_input[m_pos] == '}')
                {
                    ++m_pos;
                    return JsonValue{ std::move(obj) };
                }

                while (m_pos < m_input.size())
                {
                    SkipWhitespace();
                    auto key = ParseString();
                    if (!key.has_value())
                    {
                        return std::nullopt;
                    }

                    SkipWhitespace();
                    if (m_pos >= m_input.size() || m_input[m_pos] != ':')
                    {
                        return std::nullopt;
                    }
                    ++m_pos;

                    SkipWhitespace();
                    auto value = ParseValue(depth + 1);
                    if (!value.has_value())
                    {
                        return std::nullopt;
                    }

                    SetObjectMember(obj, *key, std::move(*value));

                    SkipWhitespace();
                    if (m_pos >= m_input.size())
                    {
                        return std::nullopt;
                    }
                    if (m_input[m_pos] == ',')
                    {
                        ++m_pos;
                        continue;
                    }
                    if (m_input[m_pos] == '}')
                    {
                        ++m_pos;
                        return JsonValue{ std::move(obj) };
                    }
                    return std::nullopt;
                }

                return std::nullopt;
            }

            std::optional<JsonValue> ParseValue(size_t depth)
            {
                if (m_pos >= m_input.size())
                {
                    return std::nullopt;
                }

                const char ch = m_input[m_pos];
                switch (ch)
                {
                case 'n':
                    if (ConsumeLiteral("null"))
                    {
                        return JsonValue{ nullptr };
                    }
                    return std::nullopt;
                case 't':
                    if (ConsumeLiteral("true"))
                    {
                        return JsonValue{ true };
                    }
                    return std::nullopt;
                case 'f':
                    if (ConsumeLiteral("false"))
                    {
                        return JsonValue{ false };
                    }
                    return std::nullopt;
                case '"':
                {
                    auto str = ParseString();
                    if (!str.has_value())
                    {
                        return std::nullopt;
                    }
                    return JsonValue{ std::move(*str) };
                }
                case '[':
                    return ParseArray(depth);
                case '{':
                    return ParseObject(depth);
                default:
                    if (ch == '-' || (ch >= '0' && ch <= '9'))
                    {
                        return ParseNumber();
                    }
                    return std::nullopt;
                }
            }

            std::string_view m_input;
            size_t m_pos = 0;
        };

        void AppendIndent(std::string& out, size_t level)
        {
            out.append(level * 2, ' ');
        }

        void AppendEscapedString(std::string& out, std::string_view value)
        {
            out.push_back('"');
            for (const char ch : value)
            {
                const auto uch = static_cast<unsigned char>(ch);
                switch (ch)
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
                        out.append(std::format("\\u{:04x}", static_cast<unsigned int>(uch)));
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

        void SerializeJsonValue(std::string& out, const JsonValue& value, size_t indent)
        {
            if (value.IsNull())
            {
                out.append("null");
            }
            else if (const auto* b = value.AsBool())
            {
                out.append(*b ? "true" : "false");
            }
            else if (const auto* i = std::get_if<int64_t>(&value.data))
            {
                out.append(std::format("{}", *i));
            }
            else if (const auto* d = std::get_if<double>(&value.data))
            {
                if (std::isfinite(*d))
                {
                    out.append(std::format("{:.17g}", *d));
                }
                else
                {
                    out.append("null");
                }
            }
            else if (const auto* s = value.AsString())
            {
                AppendEscapedString(out, *s);
            }
            else if (const auto* arr = value.AsArray())
            {
                if (arr->empty())
                {
                    out.append("[]");
                    return;
                }
                out.append("[\n");
                for (size_t idx = 0; idx < arr->size(); ++idx)
                {
                    AppendIndent(out, indent + 1);
                    SerializeJsonValue(out, (*arr)[idx], indent + 1);
                    if (idx + 1 < arr->size())
                    {
                        out.push_back(',');
                    }
                    out.push_back('\n');
                }
                AppendIndent(out, indent);
                out.push_back(']');
            }
            else if (const auto* obj = value.AsObject())
            {
                if (obj->empty())
                {
                    out.append("{}");
                    return;
                }
                out.append("{\n");
                for (size_t idx = 0; idx < obj->size(); ++idx)
                {
                    AppendIndent(out, indent + 1);
                    AppendEscapedString(out, (*obj)[idx].first);
                    out.append(": ");
                    SerializeJsonValue(out, (*obj)[idx].second, indent + 1);
                    if (idx + 1 < obj->size())
                    {
                        out.push_back(',');
                    }
                    out.push_back('\n');
                }
                AppendIndent(out, indent);
                out.push_back('}');
            }
        }

        std::optional<std::string> ReadFileUtf8(const std::filesystem::path& path)
        {
            if (path.empty())
            {
                return std::nullopt;
            }

            wil::unique_hfile file(CreateFileW(
                path.c_str(),
                GENERIC_READ,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                nullptr,
                OPEN_EXISTING,
                FILE_ATTRIBUTE_NORMAL,
                nullptr));
            if (!file)
            {
                return std::nullopt;
            }

            LARGE_INTEGER fileSize{};
            if (!GetFileSizeEx(file.get(), &fileSize) || fileSize.QuadPart < 0 ||
                static_cast<uint64_t>(fileSize.QuadPart) > kMaxSettingsFileBytes)
            {
                return std::nullopt;
            }

            std::string buffer(static_cast<size_t>(fileSize.QuadPart), '\0');
            size_t totalRead = 0;
            while (totalRead < buffer.size())
            {
                const DWORD toRead = static_cast<DWORD>(std::min<size_t>(buffer.size() - totalRead, 65536));
                DWORD bytesRead = 0;
                if (!ReadFile(file.get(), buffer.data() + totalRead, toRead, &bytesRead, nullptr))
                {
                    return std::nullopt;
                }
                if (bytesRead == 0)
                {
                    break;
                }
                totalRead += bytesRead;
            }

            buffer.resize(totalRead);
            return buffer;
        }

        void SetWrappedOrDirectProperty(JsonObject& props, std::string_view key, JsonValue newValue)
        {
            if (auto* existing = FindObjectMemberMutable(props, key))
            {
                if (auto* existingObj = existing->AsObjectMutable())
                {
                    if (FindObjectMemberMutable(*existingObj, "value") != nullptr)
                    {
                        SetObjectMember(*existingObj, "value", std::move(newValue));
                        return;
                    }
                }
                *existing = std::move(newValue);
                return;
            }

            JsonObject wrapper;
            wrapper.emplace_back("value", std::move(newValue));
            props.emplace_back(std::string{ key }, JsonValue{ std::move(wrapper) });
        }

        std::filesystem::path GetPowerDisplayFolderPath()
        {
            PWSTR localAppData = nullptr;
            std::filesystem::path base;
            if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localAppData)) && localAppData != nullptr)
            {
                base = localAppData;
                CoTaskMemFree(localAppData);
            }
            else
            {
                wchar_t* envValue = nullptr;
                size_t envLen = 0;
                if (_wdupenv_s(&envValue, &envLen, L"LOCALAPPDATA") == 0 && envValue != nullptr)
                {
                    base = envValue;
                    std::free(envValue);
                }
            }

            if (base.empty())
            {
                return {};
            }

            return base / PTSettingsHelper::settings_root_folder / L"PowerDisplay";
        }

        bool HasNonWhitespace(std::wstring_view text) noexcept
        {
            for (const wchar_t ch : text)
            {
                if (ch != L' ' && ch != L'\t' && ch != L'\r' && ch != L'\n')
                {
                    return true;
                }
            }
            return false;
        }

        void SetOptionalIntMember(JsonObject& obj, std::string_view key, const std::optional<int>& value)
        {
            if (value.has_value())
            {
                SetObjectMember(obj, key, JsonValue{ static_cast<int64_t>(*value) });
            }
            else
            {
                SetObjectMember(obj, key, JsonValue{ nullptr });
            }
        }

        std::optional<int> ReadOptionalIntMember(const JsonObject& obj, std::string_view key) noexcept
        {
            const JsonValue* node = FindObjectMember(obj, key);
            if (node == nullptr || node->IsNull())
            {
                return std::nullopt;
            }
            const auto parsed = node->AsInt64();
            if (!parsed.has_value())
            {
                return std::nullopt;
            }
            return static_cast<int>(std::clamp<int64_t>(
                *parsed,
                std::numeric_limits<int>::min(),
                std::numeric_limits<int>::max()));
        }

        bool IsValidProfileEntry(const PowerDisplayProfile& profile) noexcept
        {
            return HasNonWhitespace(profile.name) && profile.id >= 0;
        }
    }

    bool PowerDisplayProfile::IsValid() const noexcept
    {
        return IsValidProfileEntry(*this);
    }

    std::filesystem::path GetPowerDisplaySettingsPath()
    {
        const auto folder = GetPowerDisplayFolderPath();
        return folder.empty() ? std::filesystem::path{} : (folder / L"settings.json");
    }

    std::filesystem::path GetPowerDisplayProfilesPath()
    {
        const auto folder = GetPowerDisplayFolderPath();
        return folder.empty() ? std::filesystem::path{} : (folder / L"profiles.json");
    }

    bool WriteFileAtomically(const std::filesystem::path& path, std::string_view utf8Content)
    {
        if (path.empty())
        {
            return false;
        }

        std::error_code ec;
        const auto parent = path.parent_path();
        if (!parent.empty() && !std::filesystem::exists(parent, ec))
        {
            std::filesystem::create_directories(parent, ec);
            if (ec)
            {
                return false;
            }
        }

        std::filesystem::path tmpPath = path;
        tmpPath += L".tmp";

        {
            wil::unique_hfile file(CreateFileW(
                tmpPath.c_str(),
                GENERIC_WRITE,
                0,
                nullptr,
                CREATE_ALWAYS,
                FILE_ATTRIBUTE_NORMAL,
                nullptr));
            if (!file)
            {
                return false;
            }

            size_t totalWritten = 0;
            while (totalWritten < utf8Content.size())
            {
                const DWORD toWrite = static_cast<DWORD>(std::min<size_t>(utf8Content.size() - totalWritten, 65536));
                DWORD bytesWritten = 0;
                if (!WriteFile(file.get(), utf8Content.data() + totalWritten, toWrite, &bytesWritten, nullptr) ||
                    bytesWritten == 0)
                {
                    file.reset();
                    DeleteFileW(tmpPath.c_str());
                    return false;
                }
                totalWritten += bytesWritten;
            }

            if (!FlushFileBuffers(file.get()))
            {
                file.reset();
                DeleteFileW(tmpPath.c_str());
                return false;
            }
        }

        if (!MoveFileExW(tmpPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        {
            DeleteFileW(tmpPath.c_str());
            return false;
        }

        return true;
    }

    PowerDisplaySettings ParseSettingsJson(std::string_view utf8Json)
    {
        PowerDisplaySettings settings;
        StrictJsonParser parser(utf8Json);
        const auto root = parser.ParseRoot();
        if (!root.has_value())
        {
            return settings;
        }

        const auto* rootObj = root->AsObject();
        if (rootObj == nullptr)
        {
            return settings;
        }

        const auto* propsNode = FindObjectMember(*rootObj, "properties");
        const auto* propsObj = (propsNode != nullptr) ? propsNode->AsObject() : nullptr;
        if (propsObj == nullptr)
        {
            return settings;
        }

        if (const auto* hotkeyNode = UnwrapValueProperty(FindObjectMember(*propsObj, "activation_shortcut")))
        {
            if (const auto* hotkeyObj = hotkeyNode->AsObject())
            {
                if (const auto* win = FindObjectMember(*hotkeyObj, "win"); win && win->AsBool())
                {
                    settings.activationShortcut.win = *win->AsBool();
                }
                if (const auto* ctrl = FindObjectMember(*hotkeyObj, "ctrl"); ctrl && ctrl->AsBool())
                {
                    settings.activationShortcut.ctrl = *ctrl->AsBool();
                }
                if (const auto* alt = FindObjectMember(*hotkeyObj, "alt"); alt && alt->AsBool())
                {
                    settings.activationShortcut.alt = *alt->AsBool();
                }
                if (const auto* shift = FindObjectMember(*hotkeyObj, "shift"); shift && shift->AsBool())
                {
                    settings.activationShortcut.shift = *shift->AsBool();
                }
                if (const auto* code = FindObjectMember(*hotkeyObj, "code"))
                {
                    if (const auto codeVal = code->AsInt64(); codeVal.has_value() && *codeVal >= 0 && *codeVal <= 0xFFFFFFFFLL)
                    {
                        settings.activationShortcut.code = static_cast<uint32_t>(*codeVal);
                    }
                }
                if (const auto* key = FindObjectMember(*hotkeyObj, "key"); key && key->AsString())
                {
                    settings.activationShortcut.key = Utf8ToWide(*key->AsString());
                }
            }
        }

        auto readInt = [propsObj](std::string_view key, int defaultValue, int minValue, int maxValue) noexcept -> int {
            const auto* val = UnwrapValueProperty(FindObjectMember(*propsObj, key));
            if (val == nullptr)
            {
                return defaultValue;
            }
            const auto parsed = val->AsInt64();
            if (!parsed.has_value())
            {
                return defaultValue;
            }
            return static_cast<int>(std::clamp<int64_t>(*parsed, minValue, maxValue));
        };

        auto readBool = [propsObj](std::string_view key, bool defaultValue) noexcept -> bool {
            const auto* val = UnwrapValueProperty(FindObjectMember(*propsObj, key));
            if (val == nullptr)
            {
                return defaultValue;
            }
            if (const auto* b = val->AsBool())
            {
                return *b;
            }
            return defaultValue;
        };

        settings.monitorRefreshDelay = readInt("monitor_refresh_delay", settings.monitorRefreshDelay, kMinRefreshDelay, kMaxRefreshDelay);
        settings.mouseWheelIncrement = readInt("mouse_wheel_increment", settings.mouseWheelIncrement, kMinWheelIncrement, kMaxWheelIncrement);
        settings.mouseWheelControlMode = readInt("mouse_wheel_control_mode", settings.mouseWheelControlMode, kMinWheelMode, kMaxWheelMode);
        settings.restoreSettingsOnStartup = readBool("restore_settings_on_startup", settings.restoreSettingsOnStartup);
        settings.maxCompatibilityMode = readBool("max_compatibility_mode", settings.maxCompatibilityMode);
        settings.showSystemTrayIcon = readBool("show_system_tray_icon", settings.showSystemTrayIcon);
        settings.showProfileSwitcher = readBool("show_profile_switcher", settings.showProfileSwitcher);
        settings.showIdentifyMonitorsButton = readBool("show_identify_monitors_button", settings.showIdentifyMonitorsButton);
        settings.linkedLevelsActive = readBool("linked_levels_active", settings.linkedLevelsActive);

        if (const auto* excludedNode = UnwrapValueProperty(FindObjectMember(*propsObj, "excluded_from_sync_monitor_ids")))
        {
            if (const auto* excludedArr = excludedNode->AsArray())
            {
                settings.excludedFromSyncMonitorIds.clear();
                settings.excludedFromSyncMonitorIds.reserve(excludedArr->size());
                for (const auto& item : *excludedArr)
                {
                    if (const auto* str = item.AsString())
                    {
                        settings.excludedFromSyncMonitorIds.push_back(Utf8ToWide(*str));
                    }
                }
            }
        }

        return settings;
    }

    std::string SerializeSettingsJson(const PowerDisplaySettings& settings, std::string_view existingUtf8Json)
    {
        JsonValue root = JsonObject{};
        if (!existingUtf8Json.empty())
        {
            StrictJsonParser parser(existingUtf8Json);
            if (auto parsed = parser.ParseRoot(); parsed.has_value() && parsed->IsObject())
            {
                root = std::move(*parsed);
            }
        }

        auto* rootObj = root.AsObjectMutable();
        if (FindObjectMemberMutable(*rootObj, "version") == nullptr)
        {
            SetObjectMember(*rootObj, "version", JsonValue{ std::string{ "1.0" } });
        }
        if (FindObjectMemberMutable(*rootObj, "name") == nullptr)
        {
            SetObjectMember(*rootObj, "name", JsonValue{ std::string{ "PowerDisplay" } });
        }

        auto* propsNode = FindObjectMemberMutable(*rootObj, "properties");
        if (propsNode == nullptr || !propsNode->IsObject())
        {
            SetObjectMember(*rootObj, "properties", JsonValue{ JsonObject{} });
            propsNode = FindObjectMemberMutable(*rootObj, "properties");
        }
        auto* propsObj = propsNode->AsObjectMutable();

        JsonObject hotkeyObj;
        if (auto* existingHotkey = FindObjectMemberMutable(*propsObj, "activation_shortcut"))
        {
            if (auto* existingObj = existingHotkey->AsObjectMutable())
            {
                hotkeyObj = *existingObj;
            }
        }
        SetObjectMember(hotkeyObj, "win", JsonValue{ settings.activationShortcut.win });
        SetObjectMember(hotkeyObj, "ctrl", JsonValue{ settings.activationShortcut.ctrl });
        SetObjectMember(hotkeyObj, "alt", JsonValue{ settings.activationShortcut.alt });
        SetObjectMember(hotkeyObj, "shift", JsonValue{ settings.activationShortcut.shift });
        SetObjectMember(hotkeyObj, "code", JsonValue{ static_cast<int64_t>(settings.activationShortcut.code) });
        SetObjectMember(hotkeyObj, "key", JsonValue{ WideToUtf8(settings.activationShortcut.key) });
        SetObjectMember(*propsObj, "activation_shortcut", JsonValue{ std::move(hotkeyObj) });

        SetWrappedOrDirectProperty(*propsObj, "monitor_refresh_delay", JsonValue{ static_cast<int64_t>(std::clamp(settings.monitorRefreshDelay, kMinRefreshDelay, kMaxRefreshDelay)) });
        SetWrappedOrDirectProperty(*propsObj, "mouse_wheel_increment", JsonValue{ static_cast<int64_t>(std::clamp(settings.mouseWheelIncrement, kMinWheelIncrement, kMaxWheelIncrement)) });
        SetWrappedOrDirectProperty(*propsObj, "mouse_wheel_control_mode", JsonValue{ static_cast<int64_t>(std::clamp(settings.mouseWheelControlMode, kMinWheelMode, kMaxWheelMode)) });
        SetWrappedOrDirectProperty(*propsObj, "restore_settings_on_startup", JsonValue{ settings.restoreSettingsOnStartup });
        SetWrappedOrDirectProperty(*propsObj, "max_compatibility_mode", JsonValue{ settings.maxCompatibilityMode });
        SetWrappedOrDirectProperty(*propsObj, "show_system_tray_icon", JsonValue{ settings.showSystemTrayIcon });
        SetWrappedOrDirectProperty(*propsObj, "show_profile_switcher", JsonValue{ settings.showProfileSwitcher });
        SetWrappedOrDirectProperty(*propsObj, "show_identify_monitors_button", JsonValue{ settings.showIdentifyMonitorsButton });
        SetWrappedOrDirectProperty(*propsObj, "linked_levels_active", JsonValue{ settings.linkedLevelsActive });

        JsonArray excludedArr;
        excludedArr.reserve(settings.excludedFromSyncMonitorIds.size());
        for (const auto& id : settings.excludedFromSyncMonitorIds)
        {
            excludedArr.emplace_back(WideToUtf8(id));
        }

        if (auto* existingExcluded = FindObjectMemberMutable(*propsObj, "excluded_from_sync_monitor_ids"))
        {
            if (auto* existingObj = existingExcluded->AsObjectMutable(); existingObj && FindObjectMemberMutable(*existingObj, "value") != nullptr)
            {
                SetObjectMember(*existingObj, "value", JsonValue{ std::move(excludedArr) });
            }
            else
            {
                *existingExcluded = JsonValue{ std::move(excludedArr) };
            }
        }
        else
        {
            SetObjectMember(*propsObj, "excluded_from_sync_monitor_ids", JsonValue{ std::move(excludedArr) });
        }

        std::string out;
        SerializeJsonValue(out, root, 0);
        out.push_back('\n');
        return out;
    }

    PowerDisplaySettings LoadPowerDisplaySettings(const std::filesystem::path& path)
    {
        const auto content = ReadFileUtf8(path);
        if (!content.has_value())
        {
            return {};
        }
        return ParseSettingsJson(*content);
    }

    bool SavePowerDisplaySettings(const PowerDisplaySettings& settings, const std::filesystem::path& path)
    {
        const auto existing = ReadFileUtf8(path);
        const std::string json = SerializeSettingsJson(settings, existing.has_value() ? std::string_view{ *existing } : std::string_view{});
        return WriteFileAtomically(path, json);
    }

    std::vector<PowerDisplayProfile> ParseProfilesJson(std::string_view utf8Json)
    {
        std::vector<PowerDisplayProfile> profiles;
        StrictJsonParser parser(utf8Json);
        const auto root = parser.ParseRoot();
        if (!root.has_value())
        {
            return profiles;
        }

        const JsonArray* arrayNode = root->AsArray();
        if (arrayNode == nullptr)
        {
            if (const auto* rootObj = root->AsObject())
            {
                if (const auto* profilesField = FindObjectMember(*rootObj, "profiles"))
                {
                    arrayNode = profilesField->AsArray();
                }
            }
        }

        if (arrayNode == nullptr)
        {
            return profiles;
        }

        for (const auto& entry : *arrayNode)
        {
            const auto* obj = entry.AsObject();
            if (obj == nullptr)
            {
                continue;
            }

            const auto* nameNode = FindObjectMember(*obj, "name");
            const auto* nameStr = (nameNode != nullptr) ? nameNode->AsString() : nullptr;
            if (nameStr == nullptr)
            {
                continue;
            }

            PowerDisplayProfile profile;
            profile.name = Utf8ToWide(*nameStr);

            if (const auto* idNode = FindObjectMember(*obj, "id"))
            {
                if (const auto idVal = idNode->AsInt64(); idVal.has_value())
                {
                    if (*idVal < std::numeric_limits<int>::min() || *idVal > std::numeric_limits<int>::max())
                    {
                        continue;
                    }
                    profile.id = static_cast<int>(*idVal);
                }
                else
                {
                    continue;
                }
            }

            if (const auto* created = FindObjectMember(*obj, "createdDate"); created && created->AsString())
            {
                profile.createdDate = Utf8ToWide(*created->AsString());
            }
            if (const auto* modified = FindObjectMember(*obj, "lastModified"); modified && modified->AsString())
            {
                profile.lastModified = Utf8ToWide(*modified->AsString());
            }

            if (const auto* settingsNode = FindObjectMember(*obj, "monitorSettings"))
            {
                if (const auto* settingsArr = settingsNode->AsArray())
                {
                    for (const auto& item : *settingsArr)
                    {
                        const auto* itemObj = item.AsObject();
                        if (itemObj == nullptr)
                        {
                            continue;
                        }
                        const auto* monitorIdNode = FindObjectMember(*itemObj, "monitorId");
                        const auto* monitorIdStr = (monitorIdNode != nullptr) ? monitorIdNode->AsString() : nullptr;
                        if (monitorIdStr == nullptr || monitorIdStr->empty())
                        {
                            continue;
                        }

                        ProfileMonitorSetting setting;
                        setting.monitorId = Utf8ToWide(*monitorIdStr);
                        setting.brightness = ReadOptionalIntMember(*itemObj, "brightness");
                        setting.contrast = ReadOptionalIntMember(*itemObj, "contrast");
                        setting.volume = ReadOptionalIntMember(*itemObj, "volume");
                        setting.colorTemperatureVcp = ReadOptionalIntMember(*itemObj, "colorTemperatureVcp");
                        profile.monitorSettings.push_back(std::move(setting));
                    }
                }
            }

            if (profile.IsValid())
            {
                profiles.push_back(std::move(profile));
            }
        }

        return profiles;
    }

    std::string SerializeProfilesJson(const std::vector<PowerDisplayProfile>& profiles)
    {
        JsonArray arr;
        arr.reserve(profiles.size());
        for (const auto& profile : profiles)
        {
            JsonObject obj;
            SetObjectMember(obj, "name", JsonValue{ WideToUtf8(profile.name) });
            SetObjectMember(obj, "id", JsonValue{ static_cast<int64_t>(profile.id) });

            JsonArray monitorArr;
            monitorArr.reserve(profile.monitorSettings.size());
            for (const auto& setting : profile.monitorSettings)
            {
                JsonObject mObj;
                SetObjectMember(mObj, "monitorId", JsonValue{ WideToUtf8(setting.monitorId) });
                SetOptionalIntMember(mObj, "brightness", setting.brightness);
                SetOptionalIntMember(mObj, "contrast", setting.contrast);
                SetOptionalIntMember(mObj, "volume", setting.volume);
                SetOptionalIntMember(mObj, "colorTemperatureVcp", setting.colorTemperatureVcp);
                monitorArr.emplace_back(std::move(mObj));
            }
            SetObjectMember(obj, "monitorSettings", JsonValue{ std::move(monitorArr) });
            SetObjectMember(obj, "createdDate", JsonValue{ WideToUtf8(profile.createdDate) });
            SetObjectMember(obj, "lastModified", JsonValue{ WideToUtf8(profile.lastModified) });
            arr.emplace_back(std::move(obj));
        }

        JsonObject root;
        SetObjectMember(root, "profiles", JsonValue{ std::move(arr) });

        std::string out;
        SerializeJsonValue(out, JsonValue{ std::move(root) }, 0);
        out.push_back('\n');
        return out;
    }

    std::vector<PowerDisplayProfile> LoadPowerDisplayProfiles(const std::filesystem::path& path)
    {
        const auto content = ReadFileUtf8(path);
        if (!content.has_value())
        {
            return {};
        }
        return ParseProfilesJson(*content);
    }

    bool SavePowerDisplayProfiles(const std::vector<PowerDisplayProfile>& profiles, const std::filesystem::path& path)
    {
        return WriteFileAtomically(path, SerializeProfilesJson(profiles));
    }
}
