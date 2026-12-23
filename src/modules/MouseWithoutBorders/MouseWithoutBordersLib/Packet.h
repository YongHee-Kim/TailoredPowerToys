#pragma once

// DATA packet binary layout (§4). All integers little-endian.

#include "Common.h"

namespace mwb
{
    constexpr size_t PACKAGE_SIZE = 32;
    constexpr size_t PACKAGE_SIZE_EX = 64;
    constexpr size_t MachineNameOffset = 32;
    constexpr size_t MachineNameSize = 32;

    constexpr uint32_t ID_NONE = 0;
    constexpr uint32_t ID_ALL = 255;

    enum class PackageType : int32_t
    {
        NotSet = 0,
        Hi = 2,
        Hello = 3,
        ByeBye = 4,
        Heartbeat = 20,
        Awake = 21,
        HideMouse = 50,
        Heartbeat_ex = 51,
        Heartbeat_ex_l2 = 52,
        Heartbeat_ex_l3 = 53,
        Clipboard = 69,
        ClipboardDragDrop = 70,
        ClipboardDragDropEnd = 71,
        ExplorerDragDrop = 72,
        ClipboardCapture = 73,
        CaptureScreenCommand = 74,
        ClipboardDragDropOperation = 75,
        ClipboardDataEnd = 76,
        MachineSwitched = 77,
        ClipboardAsk = 78,
        ClipboardPush = 79,
        ShortcutsAsk = 90,
        ShortcutsData = 91,
        ShortcutsDataEnd = 92,
        NextMachine = 121,
        Keyboard = 122,
        Mouse = 123,
        ClipboardText = 124,
        ClipboardImage = 125,
        Handshake = 126,
        HandshakeAck = 127,
        Matrix = 128,
        Error = 0xFE,
        Invalid = 0xFF,
    };

    constexpr int32_t MatrixSwapFlag = 2;
    constexpr int32_t MatrixTwoRowFlag = 4;

    enum class PostAction : uint32_t
    {
        Other = 0,
        Desktop = 1,
        Mspaint = 2,
    };

    // §4.2: big (64 bytes) for the listed types and any type with bit 0x80 (Matrix family).
    bool IsBigPackage(int32_t type) noexcept;
    inline bool IsBigPackage(PackageType type) noexcept { return IsBigPackage(static_cast<int32_t>(type)); }
    constexpr bool IsMatrixType(int32_t type) noexcept { return (type & 0x80) == 0x80 && type != static_cast<int32_t>(PackageType::Error) && type != static_cast<int32_t>(PackageType::Invalid); }

    // 64-byte union-style packet. Accessors read/write the overlapping fields at their offsets.
    struct Packet
    {
        std::array<uint8_t, PACKAGE_SIZE_EX> raw{};

        Packet() = default;
        explicit Packet(PackageType type) noexcept { SetType(type); }

        int32_t TypeValue() const noexcept { return static_cast<int32_t>(ReadU32Le(&raw[0])); }
        PackageType Type() const noexcept { return static_cast<PackageType>(TypeValue()); }
        void SetType(int32_t t) noexcept { WriteU32Le(&raw[0], static_cast<uint32_t>(t)); }
        void SetType(PackageType t) noexcept { SetType(static_cast<int32_t>(t)); }

        int32_t Id() const noexcept { return GetI32(4); }
        void SetId(int32_t v) noexcept { SetI32(4, v); }
        uint32_t Src() const noexcept { return ReadU32Le(&raw[8]); }
        void SetSrc(uint32_t v) noexcept { WriteU32Le(&raw[8], v); }
        uint32_t Des() const noexcept { return ReadU32Le(&raw[12]); }
        void SetDes(uint32_t v) noexcept { WriteU32Le(&raw[12], v); }

        int64_t DateTime() const noexcept { return static_cast<int64_t>(ReadU64Le(&raw[16])); }
        void SetDateTime(int64_t v) noexcept { WriteU64Le(&raw[16], static_cast<uint64_t>(v)); }

        // MOUSEDATA
        int32_t MouseX() const noexcept { return GetI32(16); }
        int32_t MouseY() const noexcept { return GetI32(20); }
        int32_t WheelDelta() const noexcept { return GetI32(24); }
        int32_t MouseFlags() const noexcept { return GetI32(28); }
        void SetMouse(int32_t x, int32_t y, int32_t wheelDelta, int32_t flags) noexcept
        {
            SetI32(16, x);
            SetI32(20, y);
            SetI32(24, wheelDelta);
            SetI32(28, flags);
        }

        // KEYBDDATA
        int32_t KeyVk() const noexcept { return GetI32(24); }
        int32_t KeyFlags() const noexcept { return GetI32(28); }
        void SetKeyboard(int32_t vk, int32_t flags) noexcept
        {
            SetI32(24, vk);
            SetI32(28, flags);
        }

        // Machine1..Machine4 (index 0..3)
        uint32_t Machine(size_t index) const noexcept { return index < 4 ? ReadU32Le(&raw[16 + index * 4]) : 0; }
        void SetMachine(size_t index, uint32_t v) noexcept
        {
            if (index < 4)
                WriteU32Le(&raw[16 + index * 4], v);
        }

        uint32_t PostActionValue() const noexcept { return ReadU32Le(&raw[16]); }
        void SetPostAction(uint32_t v) noexcept { WriteU32Le(&raw[16], v); }

        // ASCII, space padded to 32; read trims whitespace and NUL.
        std::wstring MachineName() const;
        void SetMachineName(std::wstring_view name) noexcept;

        bool IsBig() const noexcept { return IsBigPackage(TypeValue()); }
        size_t WireSize() const noexcept { return IsBig() ? PACKAGE_SIZE_EX : PACKAGE_SIZE; }
        std::span<const uint8_t> Bytes() const noexcept { return std::span<const uint8_t>(raw.data(), WireSize()); }

    private:
        int32_t GetI32(size_t off) const noexcept { return static_cast<int32_t>(ReadU32Le(&raw[off])); }
        void SetI32(size_t off, int32_t v) noexcept { WriteU32Le(&raw[off], static_cast<uint32_t>(v)); }
    };

    // All known PackageType values (for classification tests / dispatch tables).
    std::span<const PackageType> AllPackageTypes() noexcept;
}
