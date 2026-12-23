#include "MessageFrame.h"

#include <Windows.h>

#include <algorithm>

namespace mwb
{
    Bytes EncodeFrame(const Packet& packet, uint32_t magic)
    {
        Bytes b(packet.Bytes().begin(), packet.Bytes().end());
        b[3] = static_cast<uint8_t>((magic >> 24) & 0xFF);
        b[2] = static_cast<uint8_t>((magic >> 16) & 0xFF);
        b[1] = 0;
        b[1] = FrameChecksum(b);
        return b;
    }

    void NormalizeFrameHead(std::span<uint8_t, PACKAGE_SIZE> b, uint32_t magic) noexcept
    {
        const uint32_t wireMagic = (static_cast<uint32_t>(b[3]) << 24) + (static_cast<uint32_t>(b[2]) << 16);
        if (wireMagic != (magic & 0xFFFF0000u))
            b[0] = 0xFF;
        if (b[1] != FrameChecksum(b))
            b[0] = 0xFF;
        b[1] = 0;
        b[2] = 0;
        b[3] = 0;
    }

    bool WriteMessageFrame(IByteStream& stream, const Packet& packet, uint32_t magic)
    {
        const Bytes frame = EncodeFrame(packet, magic);
        return stream.Write(frame) && stream.Flush();
    }

    FrameStatus ReadMessageFrame(IByteStream& stream, uint32_t magic, Packet& out)
    {
        out = Packet{};
        std::span<uint8_t, PACKAGE_SIZE> head(out.raw.data(), PACKAGE_SIZE);
        if (ReadExact(stream, head) != ReadStatus::Ok)
            return FrameStatus::Ended;
        NormalizeFrameHead(head, magic);
        const int32_t type = out.TypeValue();
        if (type == 0 || type == static_cast<int32_t>(PackageType::Invalid) || type == static_cast<int32_t>(PackageType::Error))
            return FrameStatus::ProtocolError;
        if (IsBigPackage(type))
        {
            if (ReadExact(stream, std::span<uint8_t>(out.raw.data() + PACKAGE_SIZE, PACKAGE_SIZE)) != ReadStatus::Ok)
                return FrameStatus::Ended;
        }
        return FrameStatus::Ok;
    }

    void PrepareOutgoing(Packet& packet, PackageIdCounter& ids, uint32_t localMachineId) noexcept
    {
        packet.SetId(ids.Next());
        if (packet.Src() == 0)
            packet.SetSrc(localMachineId);
    }

    Packet MakeHandshakePacket(uint32_t localMachineId, std::wstring_view localName) noexcept
    {
        Packet p(PackageType::Handshake);
        p.SetSrc(localMachineId);
        p.SetDes(ID_NONE);
        p.SetMachineName(localName);
        return p;
    }

    bool ValidateIdentification(const Packet& received)
    {
        return received.Type() == PackageType::Handshake && IsValidMachineId(received.Src()) && !received.MachineName().empty();
    }

    bool IsProtocolErrorAfterIdentification(int32_t type) noexcept
    {
        switch (static_cast<PackageType>(type))
        {
        case PackageType::NotSet:
        case PackageType::Error:
        case PackageType::Invalid:
        case PackageType::Handshake:
        case PackageType::HandshakeAck:
            return true;
        default:
            return false;
        }
    }

    Packet MakePostIdentificationHeartbeat(bool generatedKey, std::wstring_view localName) noexcept
    {
        Packet p(generatedKey ? PackageType::Heartbeat_ex : PackageType::Heartbeat);
        p.SetDes(ID_ALL);
        p.SetMachineName(localName);
        return p;
    }

    bool ShouldRouteTo(uint32_t des, uint32_t peerId, bool peerInMatrix, std::optional<uint32_t> exceptId) noexcept
    {
        if (des == ID_ALL)
            return peerInMatrix && (!exceptId || *exceptId != peerId);
        return des == peerId;
    }

    bool DuplicateFilter::IsExempt(int32_t type) noexcept
    {
        switch (static_cast<PackageType>(type))
        {
        case PackageType::ClipboardText:
        case PackageType::ClipboardImage:
        case PackageType::ShortcutsData:
        case PackageType::Handshake:
        case PackageType::HandshakeAck:
            return true;
        default:
            return false;
        }
    }

    bool DuplicateFilter::ShouldProcess(const Packet& packet)
    {
        const int32_t type = packet.TypeValue();
        if (type == 0 || type == static_cast<int32_t>(PackageType::Invalid))
            return false;
        if (IsExempt(type))
            return true;
        const int32_t id = packet.Id();
        if (std::find(m_ids.begin(), m_ids.end(), id) != m_ids.end())
            return false;
        m_ids.push_back(id);
        if (m_ids.size() > QUEUE_SIZE)
            m_ids.pop_front();
        return true;
    }

    DispatchKind ClassifyPacket(int32_t type) noexcept
    {
        switch (static_cast<PackageType>(type))
        {
        case PackageType::NotSet:
        case PackageType::Error:
        case PackageType::Invalid:
        case PackageType::Handshake:
        case PackageType::HandshakeAck:
            return DispatchKind::ProtocolError;
        case PackageType::Keyboard:
            return DispatchKind::Keyboard;
        case PackageType::Mouse:
            return DispatchKind::Mouse;
        case PackageType::NextMachine:
            return DispatchKind::NextMachine;
        case PackageType::Heartbeat:
        case PackageType::Heartbeat_ex:
            return DispatchKind::Heartbeat;
        case PackageType::Heartbeat_ex_l2:
            return DispatchKind::HeartbeatExL2;
        case PackageType::Heartbeat_ex_l3:
            return DispatchKind::HeartbeatExL3;
        case PackageType::Awake:
            return DispatchKind::Awake;
        case PackageType::Hello:
            return DispatchKind::Hello;
        case PackageType::Hi:
            return DispatchKind::Ignore;
        case PackageType::ByeBye:
            return DispatchKind::ByeBye;
        case PackageType::Clipboard:
            return DispatchKind::ClipboardBeat;
        case PackageType::MachineSwitched:
            return DispatchKind::MachineSwitched;
        case PackageType::ClipboardAsk:
            return DispatchKind::ClipboardAsk;
        case PackageType::ClipboardText:
        case PackageType::ClipboardImage:
            return DispatchKind::SmallClipboard;
        case PackageType::ShortcutsAsk:
            return DispatchKind::ShortcutsAsk;
        case PackageType::ShortcutsData:
        case PackageType::ShortcutsDataEnd:
            return DispatchKind::ShortcutsData;
        case PackageType::HideMouse:
            return DispatchKind::HideMouse;
        case PackageType::ClipboardDragDrop:
        case PackageType::ClipboardDragDropEnd:
        case PackageType::ClipboardDragDropOperation:
        case PackageType::ExplorerDragDrop:
        case PackageType::ClipboardCapture:
        case PackageType::CaptureScreenCommand:
            return DispatchKind::Deferred;
        default:
            if (IsMatrixType(type))
                return DispatchKind::Matrix;
            return DispatchKind::Ignore;
        }
    }

    bool IsAddressedTo(const Packet& packet, uint32_t localMachineId) noexcept
    {
        return packet.Des() == localMachineId || packet.Des() == ID_ALL;
    }

    KeyInjection DecodeKeyboard(const Packet& p) noexcept
    {
        KeyInjection k;
        k.vk = static_cast<uint16_t>(p.KeyVk() & 0xFFFF);
        k.keyUp = (p.KeyFlags() & LLKHF_UP_FLAG) != 0;
        k.extended = (p.KeyFlags() & LLKHF_EXTENDED_FLAG) != 0;
        return k;
    }

    uint32_t MouseMessageToEventFlags(int32_t messageId) noexcept
    {
        switch (messageId)
        {
        case WM_LBUTTONDOWN_ID:
            return MOUSEEVENTF_LEFTDOWN;
        case WM_LBUTTONUP_ID:
            return MOUSEEVENTF_LEFTUP;
        case WM_RBUTTONDOWN_ID:
            return MOUSEEVENTF_RIGHTDOWN;
        case WM_RBUTTONUP_ID:
            return MOUSEEVENTF_RIGHTUP;
        case WM_MBUTTONDOWN_ID:
            return MOUSEEVENTF_MIDDLEDOWN;
        case WM_MBUTTONUP_ID:
            return MOUSEEVENTF_MIDDLEUP;
        case WM_MOUSEWHEEL_ID:
            return MOUSEEVENTF_WHEEL;
        case WM_XBUTTONDOWN_ID:
            return MOUSEEVENTF_XDOWN;
        case WM_XBUTTONUP_ID:
            return MOUSEEVENTF_XUP;
        case WM_MOUSEHWHEEL_ID:
            return MOUSEEVENTF_HWHEEL;
        default:
            return 0;
        }
    }
}
