#include "SvgSettings.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <ShlObj.h>

#include "../../../common/SettingsAPI/settings_root.h"

#include <cctype>
#include <charconv>
#include <cmath>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <variant>
#include <vector>

namespace
{
    struct CoTaskMemDeleter
    {
        void operator()(wchar_t* ptr) const noexcept
        {
            if (ptr != nullptr)
            {
                CoTaskMemFree(ptr);
            }
        }
    };

    using UniqueCoTaskMemWString = std::unique_ptr<wchar_t, CoTaskMemDeleter>;

    constexpr int HexDigitValue(char ch) noexcept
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

    struct JsonValue;
    using JsonObject = std::map<std::string, JsonValue, std::less<>>;
    using JsonArray = std::vector<JsonValue>;

    struct JsonValue
    {
        using Storage = std::variant<std::monostate, bool, double, std::string, JsonArray, JsonObject>;
        Storage data{};
    };

    class MiniJsonParser
    {
    public:
        explicit MiniJsonParser(std::string_view input) noexcept :
            m_input(input)
        {
        }

        bool ParseRoot(JsonValue& outRoot)
        {
            SkipBomAndWhitespace();
            if (!ParseValue(outRoot, 0))
            {
                return false;
            }
            SkipWhitespace();
            return m_pos == m_input.size();
        }

    private:
        static constexpr int kMaxDepth = 32;
        std::string_view m_input;
        size_t m_pos{ 0 };

        void SkipBomAndWhitespace() noexcept
        {
            if (m_input.size() >= 3 &&
                static_cast<unsigned char>(m_input[0]) == 0xEF &&
                static_cast<unsigned char>(m_input[1]) == 0xBB &&
                static_cast<unsigned char>(m_input[2]) == 0xBF)
            {
                m_pos = 3;
            }
            SkipWhitespace();
        }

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

        bool Consume(char expected) noexcept
        {
            if (m_pos < m_input.size() && m_input[m_pos] == expected)
            {
                ++m_pos;
                return true;
            }
            return false;
        }

        bool ParseValue(JsonValue& outValue, int depth)
        {
            if (depth > kMaxDepth)
            {
                return false;
            }
            SkipWhitespace();
            if (m_pos >= m_input.size())
            {
                return false;
            }

            const char ch = m_input[m_pos];
            if (ch == '{')
            {
                return ParseObject(outValue, depth + 1);
            }
            if (ch == '[')
            {
                return ParseArray(outValue, depth + 1);
            }
            if (ch == '"')
            {
                std::string str;
                if (!ParseString(str))
                {
                    return false;
                }
                outValue.data = std::move(str);
                return true;
            }
            if (ch == 't' && m_input.substr(m_pos, 4) == "true")
            {
                m_pos += 4;
                outValue.data = true;
                return true;
            }
            if (ch == 'f' && m_input.substr(m_pos, 5) == "false")
            {
                m_pos += 5;
                outValue.data = false;
                return true;
            }
            if (ch == 'n' && m_input.substr(m_pos, 4) == "null")
            {
                m_pos += 4;
                outValue.data = std::monostate{};
                return true;
            }
            if (ch == '-' || (ch >= '0' && ch <= '9'))
            {
                return ParseNumber(outValue);
            }
            return false;
        }

        bool ParseObject(JsonValue& outValue, int depth)
        {
            if (!Consume('{'))
            {
                return false;
            }
            JsonObject obj;
            SkipWhitespace();
            if (Consume('}'))
            {
                outValue.data = std::move(obj);
                return true;
            }
            while (m_pos < m_input.size())
            {
                SkipWhitespace();
                std::string key;
                if (!ParseString(key))
                {
                    return false;
                }
                SkipWhitespace();
                if (!Consume(':'))
                {
                    return false;
                }
                JsonValue val;
                if (!ParseValue(val, depth))
                {
                    return false;
                }
                obj.insert_or_assign(std::move(key), std::move(val));
                SkipWhitespace();
                if (Consume('}'))
                {
                    outValue.data = std::move(obj);
                    return true;
                }
                if (!Consume(','))
                {
                    return false;
                }
            }
            return false;
        }

        bool ParseArray(JsonValue& outValue, int depth)
        {
            if (!Consume('['))
            {
                return false;
            }
            JsonArray arr;
            SkipWhitespace();
            if (Consume(']'))
            {
                outValue.data = std::move(arr);
                return true;
            }
            while (m_pos < m_input.size())
            {
                JsonValue val;
                if (!ParseValue(val, depth))
                {
                    return false;
                }
                arr.push_back(std::move(val));
                SkipWhitespace();
                if (Consume(']'))
                {
                    outValue.data = std::move(arr);
                    return true;
                }
                if (!Consume(','))
                {
                    return false;
                }
            }
            return false;
        }

        static void AppendUtf8(std::string& out, uint32_t cp)
        {
            if (cp <= 0x7Fu)
            {
                out.push_back(static_cast<char>(cp));
            }
            else if (cp <= 0x7FFu)
            {
                out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
                out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
            }
            else if (cp <= 0xFFFFu)
            {
                out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
                out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
                out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
            }
            else if (cp <= 0x10FFFFu)
            {
                out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
                out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
                out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
                out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
            }
        }

        bool ParseHex4(uint32_t& outVal) noexcept
        {
            if (m_input.size() - m_pos < 4)
            {
                return false;
            }
            uint32_t val = 0;
            for (size_t i = 0; i < 4; ++i)
            {
                const int d = HexDigitValue(m_input[m_pos + i]);
                if (d < 0)
                {
                    return false;
                }
                val = (val << 4) | static_cast<uint32_t>(d);
            }
            m_pos += 4;
            outVal = val;
            return true;
        }

        bool ParseString(std::string& out)
        {
            if (!Consume('"'))
            {
                return false;
            }
            out.clear();
            while (m_pos < m_input.size())
            {
                const char ch = m_input[m_pos++];
                if (ch == '"')
                {
                    return true;
                }
                if (ch == '\\')
                {
                    if (m_pos >= m_input.size())
                    {
                        return false;
                    }
                    const char esc = m_input[m_pos++];
                    switch (esc)
                    {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u':
                    {
                        uint32_t codeUnit = 0;
                        if (!ParseHex4(codeUnit))
                        {
                            return false;
                        }
                        if (codeUnit >= 0xD800u && codeUnit <= 0xDBFFu &&
                            m_input.size() - m_pos >= 6 &&
                            m_input[m_pos] == '\\' && m_input[m_pos + 1] == 'u')
                        {
                            m_pos += 2;
                            uint32_t low = 0;
                            if (!ParseHex4(low) || low < 0xDC00u || low > 0xDFFFu)
                            {
                                return false;
                            }
                            const uint32_t cp = 0x10000u + (((codeUnit - 0xD800u) << 10) | (low - 0xDC00u));
                            AppendUtf8(out, cp);
                        }
                        else
                        {
                            AppendUtf8(out, codeUnit);
                        }
                        break;
                    }
                    default:
                        return false;
                    }
                }
                else
                {
                    out.push_back(ch);
                }
            }
            return false;
        }

        bool ParseNumber(JsonValue& outValue) noexcept
        {
            const size_t start = m_pos;
            Consume('-');
            if (m_pos >= m_input.size())
            {
                return false;
            }
            if (m_input[m_pos] == '0')
            {
                ++m_pos;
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
                return false;
            }

            if (m_pos < m_input.size() && m_input[m_pos] == '.')
            {
                ++m_pos;
                if (m_pos >= m_input.size() || m_input[m_pos] < '0' || m_input[m_pos] > '9')
                {
                    return false;
                }
                while (m_pos < m_input.size() && m_input[m_pos] >= '0' && m_input[m_pos] <= '9')
                {
                    ++m_pos;
                }
            }

            if (m_pos < m_input.size() && (m_input[m_pos] == 'e' || m_input[m_pos] == 'E'))
            {
                ++m_pos;
                if (m_pos < m_input.size() && (m_input[m_pos] == '+' || m_input[m_pos] == '-'))
                {
                    ++m_pos;
                }
                if (m_pos >= m_input.size() || m_input[m_pos] < '0' || m_input[m_pos] > '9')
                {
                    return false;
                }
                while (m_pos < m_input.size() && m_input[m_pos] >= '0' && m_input[m_pos] <= '9')
                {
                    ++m_pos;
                }
            }

            const std::string_view token = m_input.substr(start, m_pos - start);
            double number = 0.0;
            const auto res = std::from_chars(token.data(), token.data() + token.size(), number);
            if (res.ec != std::errc{} || !std::isfinite(number))
            {
                return false;
            }
            outValue.data = number;
            return true;
        }
    };

    const JsonValue* LookupSetting(const JsonObject& root, const JsonObject* props, std::string_view key) noexcept
    {
        const JsonValue* found = nullptr;
        if (props != nullptr)
        {
            const auto it = props->find(key);
            if (it != props->end())
            {
                found = &it->second;
            }
        }
        if (found == nullptr)
        {
            const auto it = root.find(key);
            if (it != root.end())
            {
                found = &it->second;
            }
        }
        if (found == nullptr)
        {
            return nullptr;
        }
        if (const auto* wrapper = std::get_if<JsonObject>(&found->data); wrapper != nullptr)
        {
            const auto valIt = wrapper->find("value");
            if (valIt != wrapper->end())
            {
                return &valIt->second;
            }
            return nullptr;
        }
        return found;
    }

    bool TryReadInt(const JsonValue* value, int& outInt) noexcept
    {
        if (value == nullptr)
        {
            return false;
        }
        if (const auto* num = std::get_if<double>(&value->data); num != nullptr)
        {
            const double rounded = std::round(*num);
            if (std::fabs(*num - rounded) < 1e-6 && rounded >= -1000.0 && rounded <= 1000.0)
            {
                outInt = static_cast<int>(rounded);
                return true;
            }
            return false;
        }
        if (const auto* str = std::get_if<std::string>(&value->data); str != nullptr)
        {
            int parsed = 0;
            const auto res = std::from_chars(str->data(), str->data() + str->size(), parsed);
            if (res.ec == std::errc{} && res.ptr == str->data() + str->size())
            {
                outInt = parsed;
                return true;
            }
        }
        return false;
    }

    bool TryReadString(const JsonValue* value, std::string_view& outStr) noexcept
    {
        if (value == nullptr)
        {
            return false;
        }
        if (const auto* str = std::get_if<std::string>(&value->data); str != nullptr)
        {
            outStr = *str;
            return true;
        }
        return false;
    }
}

bool ParseHexColorRgb(std::string_view hex, uint32_t& outRgb) noexcept
{
    while (!hex.empty() && std::isspace(static_cast<unsigned char>(hex.front())))
    {
        hex.remove_prefix(1);
    }
    while (!hex.empty() && std::isspace(static_cast<unsigned char>(hex.back())))
    {
        hex.remove_suffix(1);
    }
    if (!hex.empty() && hex.front() == '#')
    {
        hex.remove_prefix(1);
    }
    if (hex.size() != 6)
    {
        return false;
    }

    uint32_t rgb = 0;
    for (const char ch : hex)
    {
        const int digit = HexDigitValue(ch);
        if (digit < 0)
        {
            return false;
        }
        rgb = (rgb << 4) | static_cast<uint32_t>(digit);
    }
    outRgb = rgb;
    return true;
}

SvgSettings ParseSvgSettingsJson(std::string_view jsonText) noexcept
{
    SvgSettings settings;
    try
    {
        if (jsonText.empty())
        {
            return settings;
        }

        MiniJsonParser parser(jsonText);
        JsonValue rootValue;
        if (!parser.ParseRoot(rootValue))
        {
            return settings;
        }

        const auto* rootObj = std::get_if<JsonObject>(&rootValue.data);
        if (rootObj == nullptr)
        {
            return settings;
        }

        const JsonObject* propsObj = nullptr;
        const auto propsIt = rootObj->find("properties");
        if (propsIt != rootObj->end())
        {
            propsObj = std::get_if<JsonObject>(&propsIt->second.data);
        }

        int modeInt = 0;
        if (TryReadInt(LookupSetting(*rootObj, propsObj, "svg-previewer-background-color-mode"), modeInt))
        {
            if (modeInt >= 0 && modeInt <= 2)
            {
                settings.backgroundMode = static_cast<SvgBackgroundMode>(modeInt);
            }
        }

        std::string_view colorStr;
        if (TryReadString(LookupSetting(*rootObj, propsObj, "svg-previewer-background-solid-color"), colorStr))
        {
            uint32_t rgb = 0;
            if (ParseHexColorRgb(colorStr, rgb))
            {
                settings.solidColorRgb = rgb;
            }
        }

        int shadeInt = 0;
        if (TryReadInt(LookupSetting(*rootObj, propsObj, "svg-previewer-background-checkered-shade"), shadeInt))
        {
            if (shadeInt >= 0 && shadeInt <= 1)
            {
                settings.checkeredShade = static_cast<SvgCheckeredShade>(shadeInt);
            }
        }
    }
    catch (...)
    {
        return SvgSettings{};
    }

    return settings;
}

std::filesystem::path GetDefaultSvgSettingsPath()
{
    wchar_t* rawLocalAppData = nullptr;
    const HRESULT hr = SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &rawLocalAppData);
    const UniqueCoTaskMemWString localAppData(rawLocalAppData);
    if (FAILED(hr) || !localAppData)
    {
        return {};
    }
    return std::filesystem::path(localAppData.get()) / PTSettingsHelper::settings_root_folder / L"File Explorer" / L"settings.json";
}

SvgSettings LoadSvgSettingsFromFile(const std::filesystem::path& path)
{
    if (path.empty())
    {
        return {};
    }

    std::error_code ec;
    const auto fileSize = std::filesystem::file_size(path, ec);
    if (ec || fileSize == 0 || fileSize > 4u * 1024u * 1024u)
    {
        return {};
    }

    std::ifstream file(path, std::ios::binary);
    if (!file.is_open())
    {
        return {};
    }

    std::string content(static_cast<size_t>(fileSize), '\0');
    file.read(content.data(), static_cast<std::streamsize>(content.size()));
    if (!file)
    {
        content.resize(static_cast<size_t>(file.gcount()));
    }
    return ParseSvgSettingsJson(content);
}
