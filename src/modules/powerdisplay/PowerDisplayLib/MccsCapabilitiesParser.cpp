// Copyright (c) Microsoft Corporation
// The Microsoft Corporation licenses this file to you under the MIT license.
// See the LICENSE file in the project root for more information.

#include "MccsCapabilitiesParser.h"

#include <algorithm>
#include <array>
#include <string>

namespace PowerDisplayCore
{
    namespace
    {
        constexpr bool IsAsciiWhitespace(char ch) noexcept
        {
            return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
        }

        constexpr bool IsAsciiAlphaNum(char ch) noexcept
        {
            return (ch >= '0' && ch <= '9') ||
                   (ch >= 'a' && ch <= 'z') ||
                   (ch >= 'A' && ch <= 'Z');
        }

        constexpr char ToLowerAscii(char ch) noexcept
        {
            if (ch >= 'A' && ch <= 'Z')
            {
                return static_cast<char>(ch - 'A' + 'a');
            }
            return ch;
        }

        bool TryParseHex(std::string_view token, uint32_t& outValue) noexcept
        {
            if (token.empty() || token.size() > 8)
            {
                return false;
            }

            uint32_t value = 0;
            for (const char ch : token)
            {
                uint32_t digit = 0;
                if (ch >= '0' && ch <= '9')
                {
                    digit = static_cast<uint32_t>(ch - '0');
                }
                else if (ch >= 'a' && ch <= 'f')
                {
                    digit = static_cast<uint32_t>(ch - 'a' + 10);
                }
                else if (ch >= 'A' && ch <= 'F')
                {
                    digit = static_cast<uint32_t>(ch - 'A' + 10);
                }
                else
                {
                    return false;
                }

                value = (value << 4U) | digit;
            }

            outValue = value;
            return true;
        }

        size_t FindVcpSectionStart(std::string_view text) noexcept
        {
            for (size_t i = 0; i + 3 < text.size(); ++i)
            {
                if (i > 0 && IsAsciiAlphaNum(text[i - 1]))
                {
                    continue;
                }

                if (ToLowerAscii(text[i]) == 'v' &&
                    ToLowerAscii(text[i + 1]) == 'c' &&
                    ToLowerAscii(text[i + 2]) == 'p')
                {
                    size_t pos = i + 3;
                    while (pos < text.size() && IsAsciiWhitespace(text[pos]))
                    {
                        ++pos;
                    }
                    if (pos < text.size() && text[pos] == '(')
                    {
                        return pos + 1;
                    }
                }
            }

            return std::string_view::npos;
        }

        void AppendUniqueValue(std::vector<uint32_t>& values, uint32_t value)
        {
            if (std::find(values.begin(), values.end(), value) == values.end())
            {
                values.push_back(value);
            }
        }

        void ParseDiscreteValues(std::string_view text, size_t& pos, std::vector<uint32_t>& outValues)
        {
            // Assumes caller already consumed the opening '('.
            int depth = 1;
            while (pos < text.size() && depth > 0)
            {
                const char ch = text[pos];
                if (ch == '(')
                {
                    ++depth;
                    ++pos;
                    continue;
                }
                if (ch == ')')
                {
                    --depth;
                    ++pos;
                    continue;
                }
                if (IsAsciiAlphaNum(ch))
                {
                    const size_t start = pos;
                    while (pos < text.size() && IsAsciiAlphaNum(text[pos]))
                    {
                        ++pos;
                    }

                    if (depth == 1)
                    {
                        uint32_t parsedValue = 0;
                        if (TryParseHex(text.substr(start, pos - start), parsedValue))
                        {
                            AppendUniqueValue(outValues, parsedValue);
                        }
                    }
                    continue;
                }

                ++pos;
            }
        }
    }

    bool ParsedCapabilities::Supports(uint8_t code) const noexcept
    {
        return std::find(codes.begin(), codes.end(), code) != codes.end();
    }

    ParsedCapabilities ParseMccsCapabilities(std::string_view capabilities)
    {
        ParsedCapabilities result;
        size_t pos = FindVcpSectionStart(capabilities);
        if (pos == std::string_view::npos)
        {
            return result;
        }

        std::array<bool, 256> seen{};
        while (pos < capabilities.size())
        {
            const char ch = capabilities[pos];
            if (IsAsciiWhitespace(ch))
            {
                ++pos;
                continue;
            }
            if (ch == ')')
            {
                break;
            }
            if (ch == '(')
            {
                // Unexpected nested group without a preceding VCP code; balance parentheses and skip.
                ++pos;
                int nestedDepth = 1;
                while (pos < capabilities.size() && nestedDepth > 0)
                {
                    if (capabilities[pos] == '(')
                    {
                        ++nestedDepth;
                    }
                    else if (capabilities[pos] == ')')
                    {
                        --nestedDepth;
                    }
                    ++pos;
                }
                continue;
            }
            if (!IsAsciiAlphaNum(ch))
            {
                ++pos;
                continue;
            }

            const size_t tokenStart = pos;
            while (pos < capabilities.size() && IsAsciiAlphaNum(capabilities[pos]))
            {
                ++pos;
            }
            const std::string_view token = capabilities.substr(tokenStart, pos - tokenStart);

            uint32_t parsedCode = 0;
            const bool validCode = token.size() <= 2 && TryParseHex(token, parsedCode) && parsedCode <= 0xFFU;

            while (pos < capabilities.size() && IsAsciiWhitespace(capabilities[pos]))
            {
                ++pos;
            }

            std::vector<uint32_t> discrete;
            if (pos < capabilities.size() && capabilities[pos] == '(')
            {
                ++pos;
                ParseDiscreteValues(capabilities, pos, discrete);
            }

            if (validCode)
            {
                const auto code = static_cast<uint8_t>(parsedCode);
                if (!seen[code])
                {
                    seen[code] = true;
                    result.codes.push_back(code);
                }

                if (!discrete.empty())
                {
                    auto& target = result.discreteValues[code];
                    for (const uint32_t value : discrete)
                    {
                        AppendUniqueValue(target, value);
                    }
                }
            }
        }

        return result;
    }

    ParsedCapabilities ParseMccsCapabilities(std::wstring_view capabilities)
    {
        std::string ascii;
        ascii.reserve(capabilities.size());
        for (const wchar_t ch : capabilities)
        {
            if (ch >= 0 && ch <= 0x7F)
            {
                ascii.push_back(static_cast<char>(ch));
            }
            else
            {
                ascii.push_back(' ');
            }
        }

        return ParseMccsCapabilities(std::string_view{ ascii });
    }
}
