#pragma once

// Message channel framing (§5), identification (§6), duplicate suppression, dispatch classification (§7)
// and input encoding helpers (§7.1/§7.2).

#include "Packet.h"
#include "Transport.h"

#include <atomic>
#include <deque>

namespace mwb
{
    // ---- Frame encode/decode (§5) ---------------------------------------------------------------
    // sum(b[2..31]) mod 256
    constexpr uint8_t FrameChecksum(std::span<const uint8_t> first32) noexcept
    {
        uint32_t sum = 0;
        for (size_t i = 2; i < PACKAGE_SIZE && i < first32.size(); ++i)
            sum += first32[i];
        return static_cast<uint8_t>(sum & 0xFF);
    }

    // Serializes the packet (32/64 bytes) with magic bytes and checksum applied.
    Bytes EncodeFrame(const Packet& packet, uint32_t magic);

    // Validates and normalizes the first 32 wire bytes in place (§5.2 steps 2-4):
    // marks b[0] = 0xFF on magic/checksum mismatch, then zeroes b[1..3].
    void NormalizeFrameHead(std::span<uint8_t, PACKAGE_SIZE> head, uint32_t magic) noexcept;

    enum class FrameStatus
    {
        Ok,
        Ended,         // EOF / short read / I/O error: connection ended
        ProtocolError, // type is 0, Invalid or Error: drop connection
    };

    bool WriteMessageFrame(IByteStream& stream, const Packet& packet, uint32_t magic);
    // Reads one frame. On ProtocolError, `out` holds the parsed head (type marked) for diagnostics.
    FrameStatus ReadMessageFrame(IByteStream& stream, uint32_t magic, Packet& out);

    // Per-sender packet ID counter (seeded from the persisted PackageID setting).
    class PackageIdCounter
    {
    public:
        explicit PackageIdCounter(int32_t seed = 0) noexcept : m_value(seed) {}
        int32_t Next() noexcept { return ++m_value; }
        int32_t Current() const noexcept { return m_value.load(); }

    private:
        std::atomic<int32_t> m_value;
    };

    // Normal send path (§5.1): Id = ++counter; Src = local if 0.
    void PrepareOutgoing(Packet& packet, PackageIdCounter& ids, uint32_t localMachineId) noexcept;

    // ---- Identification (§6) -------------------------------------------------------------------
    // not 0 and not 255
    constexpr bool IsValidMachineId(uint32_t id) noexcept
    {
        return id != ID_NONE && id != ID_ALL;
    }
    // Handshake (big) with Src = local id, name = local name, Des = 0, Id = 0.
    Packet MakeHandshakePacket(uint32_t localMachineId, std::wstring_view localName) noexcept;
    // Valid iff Type == Handshake, Src not 0/255, name non-blank.
    bool ValidateIdentification(const Packet& received);
    // Types that are a protocol error once identification completed.
    bool IsProtocolErrorAfterIdentification(int32_t type) noexcept;
    // Heartbeat_ex if the local key was generated this session, else Heartbeat; Des = ALL.
    Packet MakePostIdentificationHeartbeat(bool generatedKey, std::wstring_view localName) noexcept;

    // Outbound routing (§6): does a frame addressed to `des` go to the connection pinned to `peerId`?
    bool ShouldRouteTo(uint32_t des, uint32_t peerId, bool peerInMatrix, std::optional<uint32_t> exceptId = std::nullopt) noexcept;

    // ---- Duplicate suppression ------------------------------------------------------------------
    constexpr size_t QUEUE_SIZE = 50;
    class DuplicateFilter
    {
    public:
        // Returns true if the packet should be processed. Invalid/0 types return false (dropped).
        // Exempt types are processed and not recorded.
        bool ShouldProcess(const Packet& packet);
        static bool IsExempt(int32_t type) noexcept;

    private:
        std::deque<int32_t> m_ids;
    };

    // ---- Dispatch classification (§7) ---------------------------------------------------------
    enum class DispatchKind
    {
        Ignore,
        Keyboard,
        Mouse,
        NextMachine,
        Heartbeat,     // Heartbeat / Heartbeat_ex
        HeartbeatExL2,
        HeartbeatExL3,
        Awake,
        Hello,
        ByeBye,
        ClipboardBeat, // Clipboard (69)
        MachineSwitched,
        ClipboardAsk,
        SmallClipboard, // ClipboardText / ClipboardImage
        ShortcutsAsk,
        ShortcutsData,
        HideMouse,
        Matrix,
        Deferred,       // drag-drop / capture family: parse & ignore safely
        ProtocolError,  // Error/Invalid/0/Handshake/HandshakeAck after identification
    };
    DispatchKind ClassifyPacket(int32_t type) noexcept;
    // Keyboard/Mouse apply only if addressed to local or ALL.
    bool IsAddressedTo(const Packet& packet, uint32_t localMachineId) noexcept;

    // ---- Input helpers (§7.1/§7.2) -------------------------------------------------------------
    constexpr int32_t LLKHF_EXTENDED_FLAG = 0x01;
    constexpr int32_t LLKHF_INJECTED_FLAG = 0x10;
    constexpr int32_t LLKHF_ALTDOWN_FLAG = 0x20;
    constexpr int32_t LLKHF_UP_FLAG = 0x80;

    struct KeyInjection
    {
        uint16_t vk = 0;
        bool keyUp = false;
        bool extended = false;
    };
    KeyInjection DecodeKeyboard(const Packet& p) noexcept;

    constexpr int32_t MOVE_MOUSE_RELATIVE = 100000;
    constexpr int32_t XY_BY_PIXEL = 300000;

    struct MouseDelta
    {
        int32_t dx = 0;
        int32_t dy = 0;
    };
    constexpr int64_t Abs64(int32_t v) noexcept
    {
        return v < 0 ? -static_cast<int64_t>(v) : static_cast<int64_t>(v);
    }
    constexpr bool IsRelativeMouse(int32_t x, int32_t y) noexcept
    {
        return Abs64(x) >= MOVE_MOUSE_RELATIVE && Abs64(y) >= MOVE_MOUSE_RELATIVE;
    }
    // Subtract MOVE_MOUSE_RELATIVE toward zero.
    constexpr MouseDelta DecodeRelative(int32_t x, int32_t y) noexcept
    {
        return { x >= 0 ? x - MOVE_MOUSE_RELATIVE : x + MOVE_MOUSE_RELATIVE, y >= 0 ? y - MOVE_MOUSE_RELATIVE : y + MOVE_MOUSE_RELATIVE };
    }
    // Inverse of DecodeRelative.
    constexpr std::pair<int32_t, int32_t> EncodeRelative(int32_t dx, int32_t dy) noexcept
    {
        return { dx >= 0 ? dx + MOVE_MOUSE_RELATIVE : dx - MOVE_MOUSE_RELATIVE, dy >= 0 ? dy + MOVE_MOUSE_RELATIVE : dy - MOVE_MOUSE_RELATIVE };
    }
    // Pixel <-> universal [0,65535] relative to a screen rectangle (sender primary screen).
    constexpr int32_t PixelToUniversal(int32_t px, int32_t origin, int32_t extent) noexcept
    {
        return extent <= 0 ? 0 : static_cast<int32_t>((static_cast<int64_t>(px) - origin) * 65535 / extent);
    }
    constexpr int32_t UniversalToPixel(int32_t u, int32_t origin, int32_t extent) noexcept
    {
        return static_cast<int32_t>(origin + static_cast<int64_t>(u) * extent / 65535);
    }
    // Switch-location values > XY_BY_PIXEL - MOVE_MOUSE_RELATIVE are pixel coordinates offset by XY_BY_PIXEL.
    constexpr bool IsPixelSwitchLocation(int32_t v) noexcept
    {
        return v > XY_BY_PIXEL - MOVE_MOUSE_RELATIVE;
    }

    // Mouse window-message ids carried in dwFlags.
    constexpr int32_t WM_MOUSEMOVE_ID = 0x200;
    constexpr int32_t WM_LBUTTONDOWN_ID = 0x201;
    constexpr int32_t WM_LBUTTONUP_ID = 0x202;
    constexpr int32_t WM_RBUTTONDOWN_ID = 0x204;
    constexpr int32_t WM_RBUTTONUP_ID = 0x205;
    constexpr int32_t WM_MBUTTONDOWN_ID = 0x207;
    constexpr int32_t WM_MBUTTONUP_ID = 0x208;
    constexpr int32_t WM_MOUSEWHEEL_ID = 0x20A;
    constexpr int32_t WM_XBUTTONDOWN_ID = 0x20B;
    constexpr int32_t WM_XBUTTONUP_ID = 0x20C;
    constexpr int32_t WM_MOUSEHWHEEL_ID = 0x20E;

    // Maps a mouse message id to MOUSEEVENTF_* button/wheel flags (without MOVE/ABSOLUTE). 0 for move/unknown.
    uint32_t MouseMessageToEventFlags(int32_t messageId) noexcept;

    // Timing constants.
    constexpr int BIG_CLIPBOARD_DATA_TIMEOUT_MS = 30000;
    constexpr int NEXT_MACHINE_MIN_INTERVAL_MS = 100;
    constexpr int SKIP_PIXELS = 1;
    constexpr int JUMP_PIXELS = 2;
    constexpr int SCREEN_CORNER_BLOCK_PIXELS = 100;
}
