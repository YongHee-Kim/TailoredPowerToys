#include "SettingsModel.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <utility>
#include <vector>

namespace SettingsGui
{
    namespace
    {
        constexpr int kMaxJsonNestingDepth = 128;
        constexpr uint64_t kMaxSettingsFileBytes = 64ULL * 1024ULL * 1024ULL;

        enum class JsonType
        {
            Null,
            Bool,
            Number,
            String,
            Array,
            Object
        };

        struct JsonValue
        {
            JsonType type = JsonType::Null;
            bool boolValue = false;
            std::string rawNumber;
            std::string stringValue;
            std::vector<JsonValue> arrayValue;
            std::vector<std::pair<std::string, JsonValue>> objectValue;

            static JsonValue MakeNull()
            {
                return JsonValue{};
            }

            static JsonValue MakeBool(bool value)
            {
                JsonValue v;
                v.type = JsonType::Bool;
                v.boolValue = value;
                return v;
            }

            static JsonValue MakeNumber(std::string raw)
            {
                JsonValue v;
                v.type = JsonType::Number;
                v.rawNumber = std::move(raw);
                return v;
            }

            static JsonValue MakeString(std::string str)
            {
                JsonValue v;
                v.type = JsonType::String;
                v.stringValue = std::move(str);
                return v;
            }

            static JsonValue MakeArray()
            {
                JsonValue v;
                v.type = JsonType::Array;
                return v;
            }

            static JsonValue MakeObject()
            {
                JsonValue v;
                v.type = JsonType::Object;
                return v;
            }

            const JsonValue* FindObjectField(std::string_view key) const noexcept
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

            JsonValue* FindOrCreateObjectField(std::string_view key)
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
        };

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

    std::array<ModuleSlotInfo, kGridSlotCount> BuildDefaultGridSlots()
    {
        std::array<ModuleSlotInfo, kGridSlotCount> slots{};

        slots[0] = { true, L"Always On Top", L"AlwaysOnTop", L"PowerToys.AlwaysOnTopModuleInterface.dll", true, false };
        slots[1] = { true, L"Grab And Move", L"GrabAndMove", L"PowerToys.GrabAndMoveModuleInterface.dll", true, false };
        slots[2] = { true, L"Shortcut Guide", L"Shortcut Guide", L"PowerToys.ShortcutGuideModuleInterface.dll", true, false };
        slots[3] = { true, L"Awake", L"Awake", L"PowerToys.AwakeModuleInterface.dll", true, false };
        slots[4] = { true, L"Color Picker", L"ColorPicker", L"PowerToys.ColorPicker.dll", true, false };
        slots[5] = { true, L"File Explorer Add-ons", L"File Explorer", L"PowerToys.powerpreview.dll", true, false };
        slots[6] = { true, L"Power Display", L"PowerDisplay", L"PowerToys.PowerDisplayModuleInterface.dll", true, false };
        slots[7] = { true, L"Mouse Without Borders", L"MouseWithoutBorders", L"PowerToys.MouseWithoutBordersModuleInterface.dll", false, false, false };
        slots[8] = { true, L"Display Toggle", L"DisplayToggle", L"PowerToys.DisplayToggleModuleInterface.dll", true, false, true };
        slots[9] = { true, L"PowerRename", L"PowerRename", L"PowerToys.PowerRenameExt.dll", true, false, true };

        return slots;
    }

    void ApplyEnabledStatesFromJson(std::array<ModuleSlotInfo, kGridSlotCount>& slots, std::string_view utf8Json)
    {
        for (auto& slot : slots)
        {
            if (slot.occupied)
            {
                slot.enabled = slot.defaultEnabled;
            }
        }

        const std::string_view jsonText = StripUtf8Bom(utf8Json);
        if (jsonText.empty())
        {
            return;
        }

        JsonValue root;
        JsonParser parser(jsonText);
        if (!parser.ParseDocument(root) || root.type != JsonType::Object)
        {
            return;
        }

        const JsonValue* enabledObj = root.FindObjectField("enabled");
        if (enabledObj == nullptr || enabledObj->type != JsonType::Object)
        {
            return;
        }

        for (auto& slot : slots)
        {
            if (!slot.occupied)
            {
                continue;
            }

            const std::string utf8Key = WideToUtf8(slot.settingsKey);
            const JsonValue* flagValue = enabledObj->FindObjectField(utf8Key);
            if (flagValue != nullptr && flagValue->type == JsonType::Bool)
            {
                slot.enabled = flagValue->boolValue;
            }
        }
    }

    std::string ToggleModuleInJson(std::string_view existingUtf8Json, std::wstring_view settingsKey, bool newEnabledValue)
    {
        JsonValue root = JsonValue::MakeObject();

        const std::string_view jsonText = StripUtf8Bom(existingUtf8Json);
        if (!jsonText.empty())
        {
            JsonValue parsed;
            JsonParser parser(jsonText);
            if (parser.ParseDocument(parsed) && parsed.type == JsonType::Object)
            {
                root = std::move(parsed);
            }
        }

        JsonValue* enabledField = root.FindOrCreateObjectField("enabled");
        if (enabledField != nullptr)
        {
            if (enabledField->type != JsonType::Object)
            {
                *enabledField = JsonValue::MakeObject();
            }

            const std::string utf8Key = WideToUtf8(settingsKey);
            JsonValue* moduleField = enabledField->FindOrCreateObjectField(utf8Key);
            if (moduleField != nullptr)
            {
                *moduleField = JsonValue::MakeBool(newEnabledValue);
            }
        }

        std::string output;
        output.reserve(jsonText.size() + 128U);
        SerializeJsonValue(output, root, 0);
        output.push_back('\n');
        return output;
    }

    void RefreshBuiltStatus(std::array<ModuleSlotInfo, kGridSlotCount>& slots, const std::wstring& exeDirectory)
    {
        const std::filesystem::path baseDir(exeDirectory);
        for (auto& slot : slots)
        {
            if (!slot.occupied || slot.dllFileName.empty() || exeDirectory.empty())
            {
                slot.built = false;
                continue;
            }

            std::error_code ec;
            const std::filesystem::path dllPath = baseDir / slot.dllFileName;
            slot.built = std::filesystem::is_regular_file(dllPath, ec) && !ec;
        }
    }

    int CountBuiltModules(const std::array<ModuleSlotInfo, kGridSlotCount>& slots)
    {
        int count = 0;
        for (const auto& slot : slots)
        {
            if (slot.occupied && slot.built)
            {
                ++count;
            }
        }
        return count;
    }

    bool ReadFileUtf8(const std::wstring& path, std::string& outUtf8)
    {
        outUtf8.clear();
        if (path.empty())
        {
            return false;
        }

        HANDLE fileHandle = CreateFileW(
            path.c_str(),
            GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr,
            OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL,
            nullptr);
        if (fileHandle == INVALID_HANDLE_VALUE)
        {
            return false;
        }

        LARGE_INTEGER fileSize{};
        if (!GetFileSizeEx(fileHandle, &fileSize) ||
            fileSize.QuadPart < 0 ||
            static_cast<uint64_t>(fileSize.QuadPart) > kMaxSettingsFileBytes)
        {
            CloseHandle(fileHandle);
            return false;
        }

        const size_t totalBytes = static_cast<size_t>(fileSize.QuadPart);
        std::string buffer;
        buffer.resize(totalBytes);

        size_t offset = 0;
        while (offset < totalBytes)
        {
            const size_t remaining = totalBytes - offset;
            const DWORD chunkSize = static_cast<DWORD>(std::min<size_t>(remaining, 1024U * 1024U));
            DWORD bytesRead = 0;
            if (!ReadFile(fileHandle, buffer.data() + offset, chunkSize, &bytesRead, nullptr))
            {
                CloseHandle(fileHandle);
                return false;
            }
            if (bytesRead == 0)
            {
                buffer.resize(offset);
                break;
            }
            offset += static_cast<size_t>(bytesRead);
        }

        CloseHandle(fileHandle);
        outUtf8 = std::move(buffer);
        return true;
    }

    bool WriteFileUtf8Atomic(const std::wstring& path, std::string_view utf8Content)
    {
        if (path.empty())
        {
            return false;
        }

        const std::filesystem::path targetPath(path);
        const std::filesystem::path parentPath = targetPath.parent_path();
        if (!parentPath.empty())
        {
            std::error_code ec;
            std::filesystem::create_directories(parentPath, ec);
            if (ec && !std::filesystem::is_directory(parentPath, ec))
            {
                return false;
            }
        }

        const std::wstring tmpPath = path + L".tmp";
        HANDLE fileHandle = CreateFileW(
            tmpPath.c_str(),
            GENERIC_WRITE,
            0,
            nullptr,
            CREATE_ALWAYS,
            FILE_ATTRIBUTE_NORMAL,
            nullptr);
        if (fileHandle == INVALID_HANDLE_VALUE)
        {
            return false;
        }

        size_t offset = 0;
        bool writeOk = true;
        while (offset < utf8Content.size())
        {
            const size_t remaining = utf8Content.size() - offset;
            const DWORD chunkSize = static_cast<DWORD>(std::min<size_t>(remaining, 1024U * 1024U));
            DWORD bytesWritten = 0;
            if (!WriteFile(fileHandle, utf8Content.data() + offset, chunkSize, &bytesWritten, nullptr) ||
                bytesWritten != chunkSize)
            {
                writeOk = false;
                break;
            }
            offset += static_cast<size_t>(bytesWritten);
        }

        if (writeOk && !FlushFileBuffers(fileHandle))
        {
            writeOk = false;
        }

        CloseHandle(fileHandle);

        if (!writeOk)
        {
            DeleteFileW(tmpPath.c_str());
            return false;
        }

        if (!MoveFileExW(tmpPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        {
            DeleteFileW(tmpPath.c_str());
            return false;
        }

        return true;
    }
}
