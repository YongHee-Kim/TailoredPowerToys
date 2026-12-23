#include "Packet.h"

namespace mwb
{
    bool IsBigPackage(int32_t type) noexcept
    {
        switch (static_cast<PackageType>(type))
        {
        case PackageType::Hello:
        case PackageType::Awake:
        case PackageType::Heartbeat:
        case PackageType::Heartbeat_ex:
        case PackageType::Handshake:
        case PackageType::HandshakeAck:
        case PackageType::ClipboardPush:
        case PackageType::Clipboard:
        case PackageType::ClipboardAsk:
        case PackageType::ClipboardImage:
        case PackageType::ClipboardText:
        case PackageType::ClipboardDataEnd:
        case PackageType::ShortcutsData:
            return true;
        default:
            return (type & 0x80) == 0x80;
        }
    }

    std::wstring Packet::MachineName() const
    {
        std::wstring s;
        s.reserve(MachineNameSize);
        for (size_t i = 0; i < MachineNameSize; ++i)
        {
            const uint8_t b = raw[MachineNameOffset + i];
            s.push_back(b < 0x80 ? static_cast<wchar_t>(b) : L'?');
        }
        return std::wstring(Trim(s));
    }

    void Packet::SetMachineName(std::wstring_view name) noexcept
    {
        for (size_t i = 0; i < MachineNameSize; ++i)
        {
            uint8_t b = 0x20;
            if (i < name.size())
            {
                const wchar_t c = name[i];
                b = c < 0x80 ? static_cast<uint8_t>(c) : static_cast<uint8_t>('?');
            }
            raw[MachineNameOffset + i] = b;
        }
    }

    std::span<const PackageType> AllPackageTypes() noexcept
    {
        static constexpr PackageType all[] = {
            PackageType::Hi,
            PackageType::Hello,
            PackageType::ByeBye,
            PackageType::Heartbeat,
            PackageType::Awake,
            PackageType::HideMouse,
            PackageType::Heartbeat_ex,
            PackageType::Heartbeat_ex_l2,
            PackageType::Heartbeat_ex_l3,
            PackageType::Clipboard,
            PackageType::ClipboardDragDrop,
            PackageType::ClipboardDragDropEnd,
            PackageType::ExplorerDragDrop,
            PackageType::ClipboardCapture,
            PackageType::CaptureScreenCommand,
            PackageType::ClipboardDragDropOperation,
            PackageType::ClipboardDataEnd,
            PackageType::MachineSwitched,
            PackageType::ClipboardAsk,
            PackageType::ClipboardPush,
            PackageType::ShortcutsAsk,
            PackageType::ShortcutsData,
            PackageType::ShortcutsDataEnd,
            PackageType::NextMachine,
            PackageType::Keyboard,
            PackageType::Mouse,
            PackageType::ClipboardText,
            PackageType::ClipboardImage,
            PackageType::Handshake,
            PackageType::HandshakeAck,
            PackageType::Matrix,
            PackageType::Error,
            PackageType::Invalid,
        };
        return all;
    }
}
