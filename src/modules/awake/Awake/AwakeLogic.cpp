#include "AwakeLogic.h"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cwchar>
#include <format>
#include <limits>
#include <variant>

namespace AwakeLogic
{
    namespace
    {
        constexpr int64_t kWindowsToUnixEpochSeconds = 11644473600LL;
        constexpr int64_t kTicksPerSecond = 10000000LL;
        constexpr size_t kMaxJsonDepth = 64;

        constexpr bool IsAsciiWhitespace(wchar_t ch) noexcept
        {
            return ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\n';
        }

        constexpr bool IsAsciiDigit(wchar_t ch) noexcept
        {
            return ch >= L'0' && ch <= L'9';
        }

        wchar_t ToAsciiLower(wchar_t ch) noexcept
        {
            if (ch >= L'A' && ch <= L'Z')
            {
                return static_cast<wchar_t>(ch - L'A' + L'a');
            }
            return ch;
        }

        bool EqualsAsciiIgnoreCase(std::wstring_view a, std::wstring_view b) noexcept
        {
            if (a.size() != b.size())
            {
                return false;
            }
            for (size_t i = 0; i < a.size(); ++i)
            {
                if (ToAsciiLower(a[i]) != ToAsciiLower(b[i]))
                {
                    return false;
                }
            }
            return true;
        }

        std::wstring_view TrimAsciiWhitespace(std::wstring_view text) noexcept
        {
            size_t start = 0;
            while (start < text.size() && IsAsciiWhitespace(text[start]))
            {
                ++start;
            }
            size_t end = text.size();
            while (end > start && IsAsciiWhitespace(text[end - 1]))
            {
                --end;
            }
            return text.substr(start, end - start);
        }

        constexpr bool IsLeapYear(int64_t year) noexcept
        {
            return (year % 4 == 0) && (year % 100 != 0 || year % 400 == 0);
        }

        int DaysInMonth(int64_t year, int month) noexcept
        {
            switch (month)
            {
            case 1:
            case 3:
            case 5:
            case 7:
            case 8:
            case 10:
            case 12:
                return 31;
            case 4:
            case 6:
            case 9:
            case 11:
                return 30;
            case 2:
                return IsLeapYear(year) ? 29 : 28;
            default:
                return 0;
            }
        }

        // Howard Hinnant's civil-to-days algorithm (days since 1970-01-01).
        constexpr int64_t DaysFromCivil(int64_t y, unsigned m, unsigned d) noexcept
        {
            y -= (m <= 2) ? 1 : 0;
            const int64_t era = (y >= 0 ? y : y - 399) / 400;
            const uint64_t yoe = static_cast<uint64_t>(y - era * 400);
            const uint64_t mp = (m > 2) ? (m - 3) : (m + 9);
            const uint64_t doy = (153 * mp + 2) / 5 + d - 1;
            const uint64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
            return era * 146097 + static_cast<int64_t>(doe) - 719468;
        }

        struct CivilDate
        {
            int64_t year = 1970;
            unsigned month = 1;
            unsigned day = 1;
        };

        // Howard Hinnant's days-to-civil algorithm (days since 1970-01-01).
        constexpr CivilDate CivilFromDays(int64_t z) noexcept
        {
            z += 719468;
            const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
            const uint64_t doe = static_cast<uint64_t>(z - era * 146097);
            const uint64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
            const int64_t y = static_cast<int64_t>(yoe) + era * 400;
            const uint64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
            const uint64_t mp = (5 * doy + 2) / 153;
            const unsigned d = static_cast<unsigned>(doy - (153 * mp + 2) / 5 + 1);
            const unsigned m = static_cast<unsigned>((mp < 10) ? (mp + 3) : (mp - 9));
            return CivilDate{ y + ((m <= 2) ? 1 : 0), m, d };
        }

        bool ParseFixedDigits(std::wstring_view text, size_t pos, size_t count, int& outValue) noexcept
        {
            if (pos + count > text.size())
            {
                return false;
            }
            int value = 0;
            for (size_t i = 0; i < count; ++i)
            {
                const wchar_t ch = text[pos + i];
                if (!IsAsciiDigit(ch))
                {
                    return false;
                }
                value = value * 10 + static_cast<int>(ch - L'0');
            }
            outValue = value;
            return true;
        }

        bool ParseStrictUint32(std::wstring_view text, uint32_t& outValue) noexcept
        {
            if (text.empty())
            {
                return false;
            }
            uint64_t value = 0;
            for (wchar_t ch : text)
            {
                if (!IsAsciiDigit(ch))
                {
                    return false;
                }
                value = value * 10 + static_cast<uint64_t>(ch - L'0');
                if (value > std::numeric_limits<uint32_t>::max())
                {
                    return false;
                }
            }
            outValue = static_cast<uint32_t>(value);
            return true;
        }

        std::optional<AwakeMode> ParseModeFromInt(double num) noexcept
        {
            if (!std::isfinite(num) || std::floor(num) != num)
            {
                return std::nullopt;
            }
            if (num < 0.0 || num > 3.0)
            {
                return std::nullopt;
            }
            return static_cast<AwakeMode>(static_cast<int>(num));
        }

        std::optional<AwakeMode> ParseModeFromString(std::wstring_view text) noexcept
        {
            if (EqualsAsciiIgnoreCase(text, L"PASSIVE"))
            {
                return AwakeMode::PASSIVE;
            }
            if (EqualsAsciiIgnoreCase(text, L"INDEFINITE"))
            {
                return AwakeMode::INDEFINITE;
            }
            if (EqualsAsciiIgnoreCase(text, L"TIMED"))
            {
                return AwakeMode::TIMED;
            }
            if (EqualsAsciiIgnoreCase(text, L"EXPIRABLE"))
            {
                return AwakeMode::EXPIRABLE;
            }
            return std::nullopt;
        }

        std::optional<uint32_t> DoubleToUint32Exact(double num) noexcept
        {
            if (!std::isfinite(num) || std::floor(num) != num)
            {
                return std::nullopt;
            }
            if (num < 0.0 || num > static_cast<double>(std::numeric_limits<uint32_t>::max()))
            {
                return std::nullopt;
            }
            return static_cast<uint32_t>(num);
        }

        // Minimal strict RFC-8259 JSON value and parser (UTF-16 input, zero COM/WinRT dependency).
        struct JsonValue;
        using JsonObject = std::vector<std::pair<std::wstring, JsonValue>>;
        using JsonArray = std::vector<JsonValue>;

        struct JsonValue
        {
            std::variant<std::nullptr_t, bool, double, std::wstring, JsonArray, JsonObject> data = nullptr;
        };

        class JsonParser
        {
        public:
            explicit JsonParser(std::wstring_view input) noexcept : m_input(input)
            {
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
            std::wstring_view m_input;
            size_t m_pos = 0;

            void SkipWhitespace() noexcept
            {
                while (m_pos < m_input.size() && IsAsciiWhitespace(m_input[m_pos]))
                {
                    ++m_pos;
                }
            }

            bool MatchLiteral(std::wstring_view literal) noexcept
            {
                if (m_pos + literal.size() > m_input.size())
                {
                    return false;
                }
                if (m_input.substr(m_pos, literal.size()) != literal)
                {
                    return false;
                }
                m_pos += literal.size();
                return true;
            }

            std::optional<uint16_t> ParseHex4() noexcept
            {
                if (m_pos + 4 > m_input.size())
                {
                    return std::nullopt;
                }
                uint16_t value = 0;
                for (size_t i = 0; i < 4; ++i)
                {
                    const wchar_t ch = m_input[m_pos + i];
                    uint16_t digit = 0;
                    if (ch >= L'0' && ch <= L'9')
                    {
                        digit = static_cast<uint16_t>(ch - L'0');
                    }
                    else if (ch >= L'a' && ch <= L'f')
                    {
                        digit = static_cast<uint16_t>(ch - L'a' + 10);
                    }
                    else if (ch >= L'A' && ch <= L'F')
                    {
                        digit = static_cast<uint16_t>(ch - L'A' + 10);
                    }
                    else
                    {
                        return std::nullopt;
                    }
                    value = static_cast<uint16_t>((value << 4) | digit);
                }
                m_pos += 4;
                return value;
            }

            std::optional<std::wstring> ParseString()
            {
                if (m_pos >= m_input.size() || m_input[m_pos] != L'"')
                {
                    return std::nullopt;
                }
                ++m_pos;
                std::wstring result;
                while (m_pos < m_input.size())
                {
                    const wchar_t ch = m_input[m_pos++];
                    if (ch == L'"')
                    {
                        return result;
                    }
                    if (ch < 0x20)
                    {
                        return std::nullopt;
                    }
                    if (ch == L'\\')
                    {
                        if (m_pos >= m_input.size())
                        {
                            return std::nullopt;
                        }
                        const wchar_t esc = m_input[m_pos++];
                        switch (esc)
                        {
                        case L'"':
                            result.push_back(L'"');
                            break;
                        case L'\\':
                            result.push_back(L'\\');
                            break;
                        case L'/':
                            result.push_back(L'/');
                            break;
                        case L'b':
                            result.push_back(L'\b');
                            break;
                        case L'f':
                            result.push_back(L'\f');
                            break;
                        case L'n':
                            result.push_back(L'\n');
                            break;
                        case L'r':
                            result.push_back(L'\r');
                            break;
                        case L't':
                            result.push_back(L'\t');
                            break;
                        case L'u':
                        {
                            const auto codeUnit = ParseHex4();
                            if (!codeUnit.has_value())
                            {
                                return std::nullopt;
                            }
                            if (*codeUnit >= 0xD800 && *codeUnit <= 0xDBFF)
                            {
                                if (!MatchLiteral(L"\\u"))
                                {
                                    return std::nullopt;
                                }
                                const auto lowUnit = ParseHex4();
                                if (!lowUnit.has_value() || *lowUnit < 0xDC00 || *lowUnit > 0xDFFF)
                                {
                                    return std::nullopt;
                                }
                                result.push_back(static_cast<wchar_t>(*codeUnit));
                                result.push_back(static_cast<wchar_t>(*lowUnit));
                            }
                            else if (*codeUnit >= 0xDC00 && *codeUnit <= 0xDFFF)
                            {
                                return std::nullopt;
                            }
                            else
                            {
                                result.push_back(static_cast<wchar_t>(*codeUnit));
                            }
                            break;
                        }
                        default:
                            return std::nullopt;
                        }
                    }
                    else
                    {
                        result.push_back(ch);
                    }
                }
                return std::nullopt;
            }

            std::optional<double> ParseNumber()
            {
                const size_t start = m_pos;
                if (m_pos < m_input.size() && m_input[m_pos] == L'-')
                {
                    ++m_pos;
                }
                if (m_pos >= m_input.size())
                {
                    return std::nullopt;
                }
                if (m_input[m_pos] == L'0')
                {
                    ++m_pos;
                }
                else if (m_input[m_pos] >= L'1' && m_input[m_pos] <= L'9')
                {
                    while (m_pos < m_input.size() && IsAsciiDigit(m_input[m_pos]))
                    {
                        ++m_pos;
                    }
                }
                else
                {
                    return std::nullopt;
                }

                if (m_pos < m_input.size() && m_input[m_pos] == L'.')
                {
                    ++m_pos;
                    if (m_pos >= m_input.size() || !IsAsciiDigit(m_input[m_pos]))
                    {
                        return std::nullopt;
                    }
                    while (m_pos < m_input.size() && IsAsciiDigit(m_input[m_pos]))
                    {
                        ++m_pos;
                    }
                }

                if (m_pos < m_input.size() && (m_input[m_pos] == L'e' || m_input[m_pos] == L'E'))
                {
                    ++m_pos;
                    if (m_pos < m_input.size() && (m_input[m_pos] == L'+' || m_input[m_pos] == L'-'))
                    {
                        ++m_pos;
                    }
                    if (m_pos >= m_input.size() || !IsAsciiDigit(m_input[m_pos]))
                    {
                        return std::nullopt;
                    }
                    while (m_pos < m_input.size() && IsAsciiDigit(m_input[m_pos]))
                    {
                        ++m_pos;
                    }
                }

                const std::wstring token(m_input.substr(start, m_pos - start));
                wchar_t* endPtr = nullptr;
                errno = 0;
                const double parsed = std::wcstod(token.c_str(), &endPtr);
                if (endPtr != token.c_str() + token.size() || !std::isfinite(parsed) || errno == ERANGE)
                {
                    return std::nullopt;
                }
                return parsed;
            }

            std::optional<JsonValue> ParseArray(size_t depth)
            {
                if (depth >= kMaxJsonDepth)
                {
                    return std::nullopt;
                }
                ++m_pos; // consume '['
                JsonArray arr;
                SkipWhitespace();
                if (m_pos < m_input.size() && m_input[m_pos] == L']')
                {
                    ++m_pos;
                    return JsonValue{ std::move(arr) };
                }

                while (true)
                {
                    SkipWhitespace();
                    auto elem = ParseValue(depth + 1);
                    if (!elem.has_value())
                    {
                        return std::nullopt;
                    }
                    arr.push_back(std::move(*elem));
                    SkipWhitespace();
                    if (m_pos >= m_input.size())
                    {
                        return std::nullopt;
                    }
                    if (m_input[m_pos] == L']')
                    {
                        ++m_pos;
                        return JsonValue{ std::move(arr) };
                    }
                    if (m_input[m_pos] != L',')
                    {
                        return std::nullopt;
                    }
                    ++m_pos;
                }
            }

            std::optional<JsonValue> ParseObject(size_t depth)
            {
                if (depth >= kMaxJsonDepth)
                {
                    return std::nullopt;
                }
                ++m_pos; // consume '{'
                JsonObject obj;
                SkipWhitespace();
                if (m_pos < m_input.size() && m_input[m_pos] == L'}')
                {
                    ++m_pos;
                    return JsonValue{ std::move(obj) };
                }

                while (true)
                {
                    SkipWhitespace();
                    auto key = ParseString();
                    if (!key.has_value())
                    {
                        return std::nullopt;
                    }
                    SkipWhitespace();
                    if (m_pos >= m_input.size() || m_input[m_pos] != L':')
                    {
                        return std::nullopt;
                    }
                    ++m_pos;
                    SkipWhitespace();
                    auto val = ParseValue(depth + 1);
                    if (!val.has_value())
                    {
                        return std::nullopt;
                    }

                    auto existing = std::find_if(obj.begin(), obj.end(), [&](const auto& entry) {
                        return entry.first == *key;
                    });
                    if (existing != obj.end())
                    {
                        existing->second = std::move(*val);
                    }
                    else
                    {
                        obj.emplace_back(std::move(*key), std::move(*val));
                    }

                    SkipWhitespace();
                    if (m_pos >= m_input.size())
                    {
                        return std::nullopt;
                    }
                    if (m_input[m_pos] == L'}')
                    {
                        ++m_pos;
                        return JsonValue{ std::move(obj) };
                    }
                    if (m_input[m_pos] != L',')
                    {
                        return std::nullopt;
                    }
                    ++m_pos;
                }
            }

            std::optional<JsonValue> ParseValue(size_t depth)
            {
                if (m_pos >= m_input.size())
                {
                    return std::nullopt;
                }
                const wchar_t ch = m_input[m_pos];
                if (ch == L'{')
                {
                    return ParseObject(depth);
                }
                if (ch == L'[')
                {
                    return ParseArray(depth);
                }
                if (ch == L'"')
                {
                    auto str = ParseString();
                    if (!str.has_value())
                    {
                        return std::nullopt;
                    }
                    return JsonValue{ std::move(*str) };
                }
                if (ch == L't')
                {
                    if (!MatchLiteral(L"true"))
                    {
                        return std::nullopt;
                    }
                    return JsonValue{ true };
                }
                if (ch == L'f')
                {
                    if (!MatchLiteral(L"false"))
                    {
                        return std::nullopt;
                    }
                    return JsonValue{ false };
                }
                if (ch == L'n')
                {
                    if (!MatchLiteral(L"null"))
                    {
                        return std::nullopt;
                    }
                    return JsonValue{ nullptr };
                }
                if (ch == L'-' || IsAsciiDigit(ch))
                {
                    auto num = ParseNumber();
                    if (!num.has_value())
                    {
                        return std::nullopt;
                    }
                    return JsonValue{ *num };
                }
                return std::nullopt;
            }
        };

        const JsonValue* FindObjectMember(const JsonObject& obj, std::wstring_view key) noexcept
        {
            for (const auto& entry : obj)
            {
                if (entry.first == key)
                {
                    return &entry.second;
                }
            }
            return nullptr;
        }

        std::wstring EscapeJsonString(std::wstring_view text)
        {
            std::wstring out;
            out.reserve(text.size() + 2);
            out.push_back(L'"');
            for (wchar_t ch : text)
            {
                switch (ch)
                {
                case L'"':
                    out.append(L"\\\"");
                    break;
                case L'\\':
                    out.append(L"\\\\");
                    break;
                case L'\b':
                    out.append(L"\\b");
                    break;
                case L'\f':
                    out.append(L"\\f");
                    break;
                case L'\n':
                    out.append(L"\\n");
                    break;
                case L'\r':
                    out.append(L"\\r");
                    break;
                case L'\t':
                    out.append(L"\\t");
                    break;
                default:
                    if (static_cast<unsigned int>(ch) < 0x20U)
                    {
                        out.append(std::format(L"\\u{:04x}", static_cast<unsigned int>(ch)));
                    }
                    else
                    {
                        out.push_back(ch);
                    }
                    break;
                }
            }
            out.push_back(L'"');
            return out;
        }

        bool SplitFlagAndValue(std::wstring_view arg, std::wstring_view& outFlag, std::optional<std::wstring_view>& outInlineValue) noexcept
        {
            const size_t eqPos = arg.find(L'=');
            if (eqPos == std::wstring_view::npos)
            {
                outFlag = arg;
                outInlineValue.reset();
                return false;
            }
            outFlag = arg.substr(0, eqPos);
            outInlineValue = arg.substr(eqPos + 1);
            return true;
        }
    } // namespace

    int64_t GetCurrentUnixSeconds() noexcept
    {
        FILETIME ft = {};
        GetSystemTimeAsFileTime(&ft);
        ULARGE_INTEGER uli = {};
        uli.LowPart = ft.dwLowDateTime;
        uli.HighPart = ft.dwHighDateTime;
        return static_cast<int64_t>(uli.QuadPart / static_cast<ULONGLONG>(kTicksPerSecond)) - kWindowsToUnixEpochSeconds;
    }

    std::wstring FormatUnixSecondsToIso8601Utc(int64_t unixSeconds)
    {
        constexpr int64_t kSecondsPerDay = 86400;
        int64_t days = unixSeconds / kSecondsPerDay;
        int64_t rem = unixSeconds % kSecondsPerDay;
        if (rem < 0)
        {
            rem += kSecondsPerDay;
            --days;
        }

        const CivilDate date = CivilFromDays(days);
        const int64_t hour = rem / 3600;
        const int64_t minute = (rem % 3600) / 60;
        const int64_t second = rem % 60;
        return std::format(L"{:04d}-{:02d}-{:02d}T{:02d}:{:02d}:{:02d}Z", date.year, date.month, date.day, hour, minute, second);
    }

    std::optional<int64_t> ParseIso8601ToUnixSeconds(std::wstring_view text) noexcept
    {
        const std::wstring_view trimmed = TrimAsciiWhitespace(text);
        if (trimmed.size() < 19)
        {
            return std::nullopt;
        }

        int year = 0;
        int month = 0;
        int day = 0;
        int hour = 0;
        int minute = 0;
        int second = 0;

        if (!ParseFixedDigits(trimmed, 0, 4, year) ||
            trimmed[4] != L'-' ||
            !ParseFixedDigits(trimmed, 5, 2, month) ||
            trimmed[7] != L'-' ||
            !ParseFixedDigits(trimmed, 8, 2, day))
        {
            return std::nullopt;
        }

        const wchar_t dateTimeSep = trimmed[10];
        if (dateTimeSep != L'T' && dateTimeSep != L't' && dateTimeSep != L' ')
        {
            return std::nullopt;
        }

        if (!ParseFixedDigits(trimmed, 11, 2, hour) ||
            trimmed[13] != L':' ||
            !ParseFixedDigits(trimmed, 14, 2, minute) ||
            trimmed[16] != L':' ||
            !ParseFixedDigits(trimmed, 17, 2, second))
        {
            return std::nullopt;
        }

        if (year < 1601 || year > 9999 || month < 1 || month > 12)
        {
            return std::nullopt;
        }
        const int maxDay = DaysInMonth(year, month);
        if (day < 1 || day > maxDay || hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 59)
        {
            return std::nullopt;
        }

        size_t pos = 19;
        if (pos < trimmed.size() && trimmed[pos] == L'.')
        {
            ++pos;
            const size_t fracStart = pos;
            while (pos < trimmed.size() && IsAsciiDigit(trimmed[pos]))
            {
                ++pos;
            }
            if (pos == fracStart)
            {
                return std::nullopt;
            }
        }

        if (pos == trimmed.size())
        {
            // Naive timestamp: interpret as local time.
            SYSTEMTIME localSt = {};
            localSt.wYear = static_cast<WORD>(year);
            localSt.wMonth = static_cast<WORD>(month);
            localSt.wDay = static_cast<WORD>(day);
            localSt.wHour = static_cast<WORD>(hour);
            localSt.wMinute = static_cast<WORD>(minute);
            localSt.wSecond = static_cast<WORD>(second);

            SYSTEMTIME utcSt = {};
            if (!TzSpecificLocalTimeToSystemTime(nullptr, &localSt, &utcSt))
            {
                return std::nullopt;
            }

            FILETIME utcFt = {};
            if (!SystemTimeToFileTime(&utcSt, &utcFt))
            {
                return std::nullopt;
            }

            ULARGE_INTEGER uli = {};
            uli.LowPart = utcFt.dwLowDateTime;
            uli.HighPart = utcFt.dwHighDateTime;
            return static_cast<int64_t>(uli.QuadPart / static_cast<ULONGLONG>(kTicksPerSecond)) - kWindowsToUnixEpochSeconds;
        }

        int64_t offsetSeconds = 0;
        const wchar_t tzIndicator = trimmed[pos++];
        if (tzIndicator == L'Z' || tzIndicator == L'z')
        {
            if (pos != trimmed.size())
            {
                return std::nullopt;
            }
        }
        else if (tzIndicator == L'+' || tzIndicator == L'-')
        {
            const int64_t sign = (tzIndicator == L'+') ? 1 : -1;
            int tzHour = 0;
            int tzMinute = 0;
            if (!ParseFixedDigits(trimmed, pos, 2, tzHour))
            {
                return std::nullopt;
            }
            pos += 2;
            if (pos < trimmed.size())
            {
                if (trimmed[pos] == L':')
                {
                    ++pos;
                }
                if (!ParseFixedDigits(trimmed, pos, 2, tzMinute))
                {
                    return std::nullopt;
                }
                pos += 2;
            }
            if (pos != trimmed.size() || tzHour < 0 || tzHour > 23 || tzMinute < 0 || tzMinute > 59)
            {
                return std::nullopt;
            }
            offsetSeconds = sign * (static_cast<int64_t>(tzHour) * 3600LL + static_cast<int64_t>(tzMinute) * 60LL);
        }
        else
        {
            return std::nullopt;
        }

        const int64_t days = DaysFromCivil(year, static_cast<unsigned>(month), static_cast<unsigned>(day));
        const int64_t naiveUnixSeconds =
            days * 86400LL +
            static_cast<int64_t>(hour) * 3600LL +
            static_cast<int64_t>(minute) * 60LL +
            static_cast<int64_t>(second);
        return naiveUnixSeconds - offsetSeconds;
    }

    int64_t ComputeRemainingSeconds(int64_t expirationUnixSeconds, int64_t nowUnixSeconds) noexcept
    {
        if (expirationUnixSeconds <= nowUnixSeconds)
        {
            return 0;
        }
        return expirationUnixSeconds - nowUnixSeconds;
    }

    std::wstring FormatRemainingDuration(int64_t remainingSeconds)
    {
        if (remainingSeconds <= 0)
        {
            return L"00:00:00";
        }
        const int64_t days = remainingSeconds / 86400;
        const int64_t hours = (remainingSeconds % 86400) / 3600;
        const int64_t minutes = (remainingSeconds % 3600) / 60;
        const int64_t seconds = remainingSeconds % 60;
        if (days > 0)
        {
            return std::format(L"{}d {:02d}:{:02d}:{:02d}", days, hours, minutes, seconds);
        }
        return std::format(L"{:02d}:{:02d}:{:02d}", hours, minutes, seconds);
    }

    EXECUTION_STATE ComputeAwakeState(
        AwakeMode mode,
        bool keepDisplayOn,
        bool isScreenLocked,
        bool allowDisplayOffWhileLocked) noexcept
    {
        switch (mode)
        {
        case AwakeMode::PASSIVE:
            return ES_CONTINUOUS;
        case AwakeMode::INDEFINITE:
        case AwakeMode::TIMED:
        case AwakeMode::EXPIRABLE:
            if (keepDisplayOn && !(isScreenLocked && allowDisplayOffWhileLocked))
            {
                return ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED;
            }
            return ES_CONTINUOUS | ES_SYSTEM_REQUIRED;
        default:
            return ES_CONTINUOUS;
        }
    }

    AwakeSettings ParseAwakeSettingsJson(const std::wstring& jsonText)
    {
        AwakeSettings settings;
        if (jsonText.empty())
        {
            return settings;
        }

        JsonParser parser(jsonText);
        const auto root = parser.ParseRoot();
        if (!root.has_value())
        {
            return settings;
        }

        const auto* rootObj = std::get_if<JsonObject>(&root->data);
        if (rootObj == nullptr)
        {
            return settings;
        }

        const JsonValue* propsValue = FindObjectMember(*rootObj, L"properties");
        if (propsValue == nullptr)
        {
            return settings;
        }

        const auto* props = std::get_if<JsonObject>(&propsValue->data);
        if (props == nullptr)
        {
            return settings;
        }

        if (const JsonValue* v = FindObjectMember(*props, L"keepDisplayOn"))
        {
            if (const auto* b = std::get_if<bool>(&v->data))
            {
                settings.keepDisplayOn = *b;
            }
        }

        if (const JsonValue* v = FindObjectMember(*props, L"allowDisplayOffWhileLocked"))
        {
            if (const auto* b = std::get_if<bool>(&v->data))
            {
                settings.allowDisplayOffWhileLocked = *b;
            }
        }

        if (const JsonValue* v = FindObjectMember(*props, L"mode"))
        {
            if (const auto* n = std::get_if<double>(&v->data))
            {
                if (const auto mode = ParseModeFromInt(*n))
                {
                    settings.mode = *mode;
                }
            }
            else if (const auto* s = std::get_if<std::wstring>(&v->data))
            {
                if (const auto mode = ParseModeFromString(*s))
                {
                    settings.mode = *mode;
                }
            }
        }

        if (const JsonValue* v = FindObjectMember(*props, L"intervalHours"))
        {
            if (const auto* n = std::get_if<double>(&v->data))
            {
                if (const auto hours = DoubleToUint32Exact(*n))
                {
                    settings.intervalHours = *hours;
                }
            }
        }

        if (const JsonValue* v = FindObjectMember(*props, L"intervalMinutes"))
        {
            if (const auto* n = std::get_if<double>(&v->data))
            {
                if (const auto minutes = DoubleToUint32Exact(*n))
                {
                    settings.intervalMinutes = *minutes;
                }
            }
        }

        if (const JsonValue* v = FindObjectMember(*props, L"expirationDateTime"))
        {
            if (const auto* s = std::get_if<std::wstring>(&v->data))
            {
                if (!s->empty() && ParseIso8601ToUnixSeconds(*s).has_value())
                {
                    settings.expirationDateTime = *s;
                }
            }
        }

        if (const JsonValue* v = FindObjectMember(*props, L"customTrayTimes"))
        {
            if (const auto* trayObj = std::get_if<JsonObject>(&v->data))
            {
                for (const auto& entry : *trayObj)
                {
                    if (entry.first.empty())
                    {
                        continue;
                    }
                    if (const auto* n = std::get_if<double>(&entry.second.data))
                    {
                        if (const auto seconds = DoubleToUint32Exact(*n))
                        {
                            settings.customTrayTimes.emplace_back(entry.first, *seconds);
                        }
                    }
                }
            }
        }

        return settings;
    }

    std::wstring SerializeAwakeSettingsJson(const AwakeSettings& settings)
    {
        const int modeInt = static_cast<int>(settings.mode);
        std::wstring json;
        json.reserve(512);
        json.append(L"{\n");
        json.append(L"  \"name\": \"Awake\",\n");
        json.append(L"  \"version\": \"1.0\",\n");
        json.append(L"  \"properties\": {\n");
        json.append(std::format(L"    \"keepDisplayOn\": {},\n", settings.keepDisplayOn ? L"true" : L"false"));
        json.append(std::format(L"    \"allowDisplayOffWhileLocked\": {},\n", settings.allowDisplayOffWhileLocked ? L"true" : L"false"));
        json.append(std::format(L"    \"mode\": {},\n", modeInt));
        json.append(std::format(L"    \"intervalHours\": {},\n", settings.intervalHours));
        json.append(std::format(L"    \"intervalMinutes\": {},\n", settings.intervalMinutes));
        json.append(std::format(L"    \"expirationDateTime\": {},\n", EscapeJsonString(settings.expirationDateTime)));

        if (settings.customTrayTimes.empty())
        {
            json.append(L"    \"customTrayTimes\": {}\n");
        }
        else
        {
            json.append(L"    \"customTrayTimes\": {\n");
            for (size_t i = 0; i < settings.customTrayTimes.size(); ++i)
            {
                const auto& [label, seconds] = settings.customTrayTimes[i];
                const wchar_t* comma = (i + 1 < settings.customTrayTimes.size()) ? L"," : L"";
                json.append(std::format(L"      {}: {}{}\n", EscapeJsonString(label), seconds, comma));
            }
            json.append(L"    }\n");
        }

        json.append(L"  }\n");
        json.append(L"}\n");
        return json;
    }

    std::vector<std::pair<std::wstring, uint32_t>> GetEffectiveTrayTimes(const AwakeSettings& settings)
    {
        std::vector<std::pair<std::wstring, uint32_t>> filtered;
        filtered.reserve(settings.customTrayTimes.size());
        for (const auto& [label, seconds] : settings.customTrayTimes)
        {
            if (!label.empty() && seconds > 0)
            {
                filtered.emplace_back(label, seconds);
            }
        }
        if (!filtered.empty())
        {
            return filtered;
        }
        return {
            { L"30 minutes", 1800U },
            { L"1 hour", 3600U },
            { L"2 hours", 7200U }
        };
    }

    AwakeCliOptions ParseCommandLine(int argc, const wchar_t* const* argv)
    {
        AwakeCliOptions opts;
        if (argc <= 1 || argv == nullptr)
        {
            return opts;
        }

        auto fail = [&](std::wstring message) -> AwakeCliOptions {
            opts.parseError = true;
            opts.errorMessage = std::move(message);
            return opts;
        };

        auto takeValue = [&](int& idx, std::wstring_view flag, const std::optional<std::wstring_view>& inlineVal) -> std::optional<std::wstring_view> {
            if (inlineVal.has_value())
            {
                return inlineVal;
            }
            if (idx + 1 >= argc || argv[idx + 1] == nullptr)
            {
                opts.parseError = true;
                opts.errorMessage = std::format(L"Missing value for argument '{}'.", flag);
                return std::nullopt;
            }
            ++idx;
            return std::wstring_view(argv[idx]);
        };

        for (int i = 1; i < argc; ++i)
        {
            if (argv[i] == nullptr)
            {
                return fail(L"Encountered null argument.");
            }
            std::wstring_view flag;
            std::optional<std::wstring_view> inlineValue;
            SplitFlagAndValue(argv[i], flag, inlineValue);

            if (EqualsAsciiIgnoreCase(flag, L"--use-pt-config"))
            {
                if (inlineValue.has_value())
                {
                    if (EqualsAsciiIgnoreCase(*inlineValue, L"true") || *inlineValue == L"1")
                    {
                        opts.usePtConfig = true;
                    }
                    else if (EqualsAsciiIgnoreCase(*inlineValue, L"false") || *inlineValue == L"0")
                    {
                        opts.usePtConfig = false;
                    }
                    else
                    {
                        return fail(std::format(L"Invalid boolean value '{}' for '--use-pt-config'.", *inlineValue));
                    }
                }
                else
                {
                    opts.usePtConfig = true;
                }
            }
            else if (EqualsAsciiIgnoreCase(flag, L"--display-on") || flag == L"-d")
            {
                if (inlineValue.has_value())
                {
                    if (EqualsAsciiIgnoreCase(*inlineValue, L"true") || *inlineValue == L"1")
                    {
                        opts.displayOn = true;
                    }
                    else if (EqualsAsciiIgnoreCase(*inlineValue, L"false") || *inlineValue == L"0")
                    {
                        opts.displayOn = false;
                    }
                    else
                    {
                        return fail(std::format(L"Invalid boolean value '{}' for '{}'.", *inlineValue, flag));
                    }
                }
                else
                {
                    opts.displayOn = true;
                }
            }
            else if (EqualsAsciiIgnoreCase(flag, L"--pid") || flag == L"-p")
            {
                const auto val = takeValue(i, flag, inlineValue);
                if (!val.has_value())
                {
                    return opts;
                }
                uint32_t parsedPid = 0;
                if (!ParseStrictUint32(*val, parsedPid) || parsedPid == 0)
                {
                    return fail(std::format(L"Invalid process ID '{}' for '{}'.", *val, flag));
                }
                opts.pid = static_cast<DWORD>(parsedPid);
            }
            else if (EqualsAsciiIgnoreCase(flag, L"--time-limit") || flag == L"-t")
            {
                const auto val = takeValue(i, flag, inlineValue);
                if (!val.has_value())
                {
                    return opts;
                }
                uint32_t seconds = 0;
                if (!ParseStrictUint32(*val, seconds))
                {
                    return fail(std::format(L"Invalid time limit '{}' for '{}'.", *val, flag));
                }
                opts.timeLimitSeconds = seconds;
            }
            else if (EqualsAsciiIgnoreCase(flag, L"--expire-at") || flag == L"-e")
            {
                const auto val = takeValue(i, flag, inlineValue);
                if (!val.has_value())
                {
                    return opts;
                }
                if (val->empty() || !ParseIso8601ToUnixSeconds(*val).has_value())
                {
                    return fail(std::format(L"Invalid ISO-8601 timestamp '{}' for '{}'.", *val, flag));
                }
                opts.expireAt = std::wstring(*val);
            }
            else
            {
                return fail(std::format(L"Unknown argument '{}'.", flag));
            }
        }

        return opts;
    }
} // namespace AwakeLogic
