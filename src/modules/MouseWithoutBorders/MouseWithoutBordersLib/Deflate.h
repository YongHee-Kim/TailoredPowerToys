#pragma once

// In-house raw DEFLATE (RFC 1951): stored-block encoder and full decoder (§9),
// plus text clipboard format encode/decode.

#include "Common.h"

namespace mwb
{
    constexpr size_t DefaultInflateLimit = 100u * 1024u * 1024u;

    // Emits stored (BTYPE=00) blocks <= 65535 bytes, final bit on the last one.
    Bytes deflate_store(std::span<const uint8_t> data);

    // Full raw inflate (stored, fixed and dynamic Huffman). Stops at the final block and ignores
    // trailing bytes. Returns nullopt on malformed/truncated input or if output exceeds maxOutput.
    std::optional<Bytes> inflate(std::span<const uint8_t> data, size_t maxOutput = DefaultInflateLimit);

    // ---- Text clipboard (§9) ------------------------------------------------------------------
    inline constexpr std::wstring_view TextFormatSeparator = L"{4CFF57F7-BEDD-43d5-AE8F-27A61E886F2F}";

    struct TextClipboard
    {
        std::optional<std::wstring> unicodeText; // TXT (CF_UNICODETEXT)
        std::optional<std::wstring> rtf;         // RTF (Rich Text Format)
        std::optional<std::wstring> html;        // HTM (HTML Format)

        bool Empty() const noexcept { return !unicodeText && !rtf && !html; }
        bool operator==(const TextClipboard&) const = default;
    };

    // Builds "TXT...SEP" "RTF...SEP" "HTM...SEP" for present formats.
    std::wstring BuildTextFormatString(const TextClipboard& clip);
    TextClipboard ParseTextFormatString(std::wstring_view s);

    // UTF-16LE + deflate_store.
    Bytes EncodeTextClipboard(const TextClipboard& clip);
    // inflate + UTF-16LE decode + parse. Tolerates trailing bytes. nullopt if inflate fails.
    std::optional<TextClipboard> DecodeTextClipboard(std::span<const uint8_t> blob, size_t maxOutput = DefaultInflateLimit);
}
