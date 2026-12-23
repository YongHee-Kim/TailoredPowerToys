#pragma once

// Clipboard wire formats (§8): small in-band chunking/reassembly, bulk-channel headers,
// data header, received file name sanitization and destination path.

#include "Packet.h"

#include <functional>

namespace mwb
{
    constexpr size_t DATA_SIZE = 48;
    constexpr size_t SmallClipboardLimit = 1024 * 1024;                     // 1 MiB payload
    constexpr size_t SmallClipboardAssembleLimit = SmallClipboardLimit + DATA_SIZE;
    constexpr size_t SmallClipboardMaxUnexpectedFrames = 100;
    constexpr size_t ShortcutsPayloadLimit = 256 * 1024;                    // 256 KiB JSON payload
    constexpr size_t ShortcutsAssembleLimit = ShortcutsPayloadLimit + DATA_SIZE;
    constexpr int64_t MAX_CLIPBOARD_FILE_SIZE = 104857600;                  // 100 MiB
    constexpr int64_t MaxClipboardMemoryPayload = 104857600;                // 100 MiB
    constexpr size_t ClipboardHeaderSize = PACKAGE_SIZE_EX;                  // 64
    constexpr size_t DataHeaderSize = 1024;
    constexpr int ClipboardReceiveWaitMs = 3000;

    // ---- Small clipboard (§8.1) ---------------------------------------------------------------
    // Produces chunk packets (Type = ClipboardText/ClipboardImage, Des = ALL, bytes 16..63 = chunk,
    // zero padded) followed by one ClipboardDataEnd packet. A 0-length payload yields only DataEnd.
    // Id/Src are left 0 for the normal send path (PrepareOutgoing).
    std::vector<Packet> ChunkSmallClipboard(std::span<const uint8_t> payload, PackageType type);

    class SmallClipboardAssembler
    {
    public:
        enum class Result
        {
            Appended,      // chunk appended, keep reading
            Done,          // ClipboardDataEnd received
            DispatchOther, // unrelated packet: caller dispatches normally, keep reading
            Aborted,       // too many unexpected frames or size limit exceeded
        };

        // Starts with the first ClipboardText/Image packet.
        explicit SmallClipboardAssembler(const Packet& first);
        Result Feed(const Packet& packet);

        PackageType Type() const noexcept { return m_type; }
        const Bytes& Data() const noexcept { return m_data; } // includes trailing zero padding
        bool Failed() const noexcept { return m_failed; }

    private:
        bool Append(const Packet& p);
        PackageType m_type;
        Bytes m_data;
        size_t m_unexpected = 0;
        bool m_failed = false;
    };

    // ---- Shortcuts sync payload (Tailored PowerToys extension) --------------------------------
    // Chunks a UTF-8 JSON payload into unicast ShortcutsData packets addressed to `des`, followed
    // by one ShortcutsDataEnd packet carrying the exact byte length in PostActionValue().
    std::vector<Packet> ChunkShortcutsPayload(std::span<const uint8_t> payload, uint32_t des);

    class ShortcutsAssembler
    {
    public:
        enum class Result
        {
            Appended,
            Done,
            DispatchOther,
            Aborted,
        };

        explicit ShortcutsAssembler(const Packet& first);
        Result Feed(const Packet& packet);

        const Bytes& Data() const noexcept { return m_data; }
        bool Failed() const noexcept { return m_failed; }

    private:
        bool Append(const Packet& p);
        Bytes m_data;
        size_t m_unexpected = 0;
        bool m_failed = false;
    };

    // ---- Bulk channel headers (§8.2) ---------------------------------------------------------
    // 64 raw bytes (no magic/checksum), Id = 0.
    Packet MakeClipboardHeader(bool clientPush, uint32_t localMachineId, std::wstring_view localName, PostAction postAction = PostAction::Other) noexcept;

    struct ClipboardHeaderContext
    {
        bool isServer = false;
        uint32_t localMachineId = 0;
        std::wstring expectedRemoteName;                                  // client side only
        std::function<std::optional<uint32_t>(std::wstring_view)> resolveName; // machine pool name -> id
        std::function<bool(uint32_t)> hasMessageConnection;
    };

    struct ClipboardHeaderDecision
    {
        bool accept = false;
        bool clientPush = false; // server side: adopted from client header
        PostAction postAction = PostAction::Other;
        uint32_t remoteId = 0;
        std::wstring remoteName;
    };

    ClipboardHeaderDecision EvaluateClipboardHeader(const Packet& received, const ClipboardHeaderContext& ctx);

    // ---- Data header -------------------------------------------------------------------------
    std::array<uint8_t, DataHeaderSize> EncodeDataHeader(int64_t length, std::wstring_view name);

    struct DataHeader
    {
        int64_t length = 0;
        std::wstring name; // "text", "image", or full source path / error notice
        bool IsText() const noexcept { return name == L"text"; }
        bool IsImage() const noexcept { return name == L"image"; }
    };
    // Rejects: missing '*', non-numeric/negative length, length > maxLength.
    std::optional<DataHeader> ParseDataHeader(std::span<const uint8_t> header, int64_t maxLength = MAX_CLIPBOARD_FILE_SIZE);

    // Error-notice data headers (length 0).
    std::wstring FolderNotSupportedNotice(std::wstring_view path);
    std::wstring FileNotFoundNotice(std::wstring_view path);
    std::wstring FileTooBigNotice(std::wstring_view path);

    // ---- Received file destination -----------------------------------------------------------
    // File name only of the sent path; rejects empty, ".", "..", invalid characters, reserved names.
    std::optional<std::wstring> SanitizeReceivedFileName(std::wstring_view sentPath);
    // <desktop>\MouseWithoutBorders\<name> (Desktop) or <desktop>\MouseWithoutBorders\ScreenCaptures\<name>.
    std::wstring ReceivedFileDirectory(std::wstring_view desktopPath, PostAction postAction);
}
