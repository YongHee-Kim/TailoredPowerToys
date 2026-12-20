#pragma once

// Shared helpers for the Mouse Without Borders wire-compatible protocol library.
// Namespace: mwb

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mwb
{
    using Bytes = std::vector<uint8_t>;

    // ---- Hex ------------------------------------------------------------------------------------
    std::string ToHex(std::span<const uint8_t> data);
    // Returns std::nullopt on odd length / invalid characters. Whitespace is ignored.
    std::optional<Bytes> FromHex(std::string_view hex);

    // ---- UTF conversions (strict) ---------------------------------------------------------------
    std::string WideToUtf8(std::wstring_view s);
    // Strict decode: returns nullopt on invalid UTF-8.
    std::optional<std::wstring> Utf8ToWide(std::string_view s);

    // UTF-16LE byte encoding helpers (platform independent).
    Bytes WideToUtf16Le(std::wstring_view s);
    std::wstring Utf16LeToWide(std::span<const uint8_t> bytes); // odd trailing byte is ignored

    // ---- Endian helpers -------------------------------------------------------------------------
    inline uint32_t ReadU32Le(const uint8_t* p) noexcept
    {
        return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
    }
    inline void WriteU32Le(uint8_t* p, uint32_t v) noexcept
    {
        p[0] = static_cast<uint8_t>(v);
        p[1] = static_cast<uint8_t>(v >> 8);
        p[2] = static_cast<uint8_t>(v >> 16);
        p[3] = static_cast<uint8_t>(v >> 24);
    }
    inline uint64_t ReadU64Le(const uint8_t* p) noexcept
    {
        return static_cast<uint64_t>(ReadU32Le(p)) | (static_cast<uint64_t>(ReadU32Le(p + 4)) << 32);
    }
    inline void WriteU64Le(uint8_t* p, uint64_t v) noexcept
    {
        WriteU32Le(p, static_cast<uint32_t>(v));
        WriteU32Le(p + 4, static_cast<uint32_t>(v >> 32));
    }

    // ---- Misc -----------------------------------------------------------------------------------
    bool ConstantTimeEquals(std::span<const uint8_t> a, std::span<const uint8_t> b) noexcept;
    void SecureZero(void* p, size_t n) noexcept;

    // ASCII case-insensitive comparisons.
    bool EqualsIgnoreCaseAscii(std::wstring_view a, std::wstring_view b) noexcept;
    bool StartsWithIgnoreCaseAscii(std::wstring_view s, std::wstring_view prefix) noexcept;
    // Unicode-aware (CompareStringOrdinal ignore case) comparison, used for machine names.
    bool EqualsIgnoreCase(std::wstring_view a, std::wstring_view b) noexcept;

    std::wstring_view Trim(std::wstring_view s) noexcept; // trims whitespace and NUL
    bool IsBlank(std::wstring_view s) noexcept;
}
