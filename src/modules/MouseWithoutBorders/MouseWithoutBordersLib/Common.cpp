#include "Common.h"

#include <Windows.h>

#include <cwctype>

namespace mwb
{
    std::string ToHex(std::span<const uint8_t> data)
    {
        static constexpr char digits[] = "0123456789abcdef";
        std::string out;
        out.reserve(data.size() * 2);
        for (uint8_t b : data)
        {
            out.push_back(digits[b >> 4]);
            out.push_back(digits[b & 0xF]);
        }
        return out;
    }

    static int HexValue(char c) noexcept
    {
        if (c >= '0' && c <= '9')
            return c - '0';
        if (c >= 'a' && c <= 'f')
            return c - 'a' + 10;
        if (c >= 'A' && c <= 'F')
            return c - 'A' + 10;
        return -1;
    }

    std::optional<Bytes> FromHex(std::string_view hex)
    {
        Bytes out;
        int hi = -1;
        for (char c : hex)
        {
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
                continue;
            const int v = HexValue(c);
            if (v < 0)
                return std::nullopt;
            if (hi < 0)
            {
                hi = v;
            }
            else
            {
                out.push_back(static_cast<uint8_t>((hi << 4) | v));
                hi = -1;
            }
        }
        if (hi >= 0)
            return std::nullopt;
        return out;
    }

    std::string WideToUtf8(std::wstring_view s)
    {
        if (s.empty())
            return {};
        const int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
        if (n <= 0)
            return {};
        std::string out(static_cast<size_t>(n), '\0');
        WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n, nullptr, nullptr);
        return out;
    }

    std::optional<std::wstring> Utf8ToWide(std::string_view s)
    {
        if (s.empty())
            return std::wstring{};
        const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), nullptr, 0);
        if (n <= 0)
            return std::nullopt;
        std::wstring out(static_cast<size_t>(n), L'\0');
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), out.data(), n);
        return out;
    }

    Bytes WideToUtf16Le(std::wstring_view s)
    {
        Bytes out;
        out.reserve(s.size() * 2);
        for (wchar_t c : s)
        {
            out.push_back(static_cast<uint8_t>(c & 0xFF));
            out.push_back(static_cast<uint8_t>((c >> 8) & 0xFF));
        }
        return out;
    }

    std::wstring Utf16LeToWide(std::span<const uint8_t> bytes)
    {
        std::wstring out;
        out.reserve(bytes.size() / 2);
        for (size_t i = 0; i + 1 < bytes.size(); i += 2)
        {
            out.push_back(static_cast<wchar_t>(bytes[i] | (bytes[i + 1] << 8)));
        }
        return out;
    }

    bool ConstantTimeEquals(std::span<const uint8_t> a, std::span<const uint8_t> b) noexcept
    {
        if (a.size() != b.size())
            return false;
        uint8_t diff = 0;
        for (size_t i = 0; i < a.size(); ++i)
            diff |= static_cast<uint8_t>(a[i] ^ b[i]);
        return diff == 0;
    }

    void SecureZero(void* p, size_t n) noexcept
    {
        if (p && n)
            SecureZeroMemory(p, n);
    }

    static constexpr wchar_t AsciiLower(wchar_t c) noexcept
    {
        return (c >= L'A' && c <= L'Z') ? static_cast<wchar_t>(c + 32) : c;
    }

    bool EqualsIgnoreCaseAscii(std::wstring_view a, std::wstring_view b) noexcept
    {
        if (a.size() != b.size())
            return false;
        for (size_t i = 0; i < a.size(); ++i)
            if (AsciiLower(a[i]) != AsciiLower(b[i]))
                return false;
        return true;
    }

    bool StartsWithIgnoreCaseAscii(std::wstring_view s, std::wstring_view prefix) noexcept
    {
        return s.size() >= prefix.size() && EqualsIgnoreCaseAscii(s.substr(0, prefix.size()), prefix);
    }

    bool EqualsIgnoreCase(std::wstring_view a, std::wstring_view b) noexcept
    {
        if (a.size() != b.size())
            return false;
        if (a.empty())
            return true;
        return CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(), static_cast<int>(b.size()), TRUE) == CSTR_EQUAL;
    }

    static bool IsTrimChar(wchar_t c) noexcept
    {
        return c == L'\0' || std::iswspace(c) != 0;
    }

    std::wstring_view Trim(std::wstring_view s) noexcept
    {
        while (!s.empty() && IsTrimChar(s.front()))
            s.remove_prefix(1);
        while (!s.empty() && IsTrimChar(s.back()))
            s.remove_suffix(1);
        return s;
    }

    bool IsBlank(std::wstring_view s) noexcept
    {
        return Trim(s).empty();
    }
}
