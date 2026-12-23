#include "ClipboardWire.h"

namespace mwb
{
    std::vector<Packet> ChunkSmallClipboard(std::span<const uint8_t> payload, PackageType type)
    {
        std::vector<Packet> packets;
        packets.reserve(payload.size() / DATA_SIZE + 2);
        for (size_t off = 0; off < payload.size(); off += DATA_SIZE)
        {
            Packet p(type); // fresh packet: no residue from previous chunk
            p.SetDes(ID_ALL);
            const size_t n = std::min(DATA_SIZE, payload.size() - off);
            std::copy_n(payload.begin() + static_cast<ptrdiff_t>(off), n, p.raw.begin() + 16);
            packets.push_back(p);
        }
        Packet end(PackageType::ClipboardDataEnd);
        end.SetDes(ID_ALL);
        packets.push_back(end);
        return packets;
    }

    SmallClipboardAssembler::SmallClipboardAssembler(const Packet& first) :
        m_type(first.Type())
    {
        if (!Append(first))
            m_failed = true;
    }

    bool SmallClipboardAssembler::Append(const Packet& p)
    {
        if (m_data.size() + DATA_SIZE > SmallClipboardAssembleLimit)
            return false;
        m_data.insert(m_data.end(), p.raw.begin() + 16, p.raw.begin() + 16 + DATA_SIZE);
        return true;
    }

    SmallClipboardAssembler::Result SmallClipboardAssembler::Feed(const Packet& packet)
    {
        if (m_failed)
            return Result::Aborted;
        const PackageType t = packet.Type();
        if (t == PackageType::ClipboardText || t == PackageType::ClipboardImage)
        {
            if (!Append(packet))
            {
                m_failed = true;
                return Result::Aborted;
            }
            return Result::Appended;
        }
        if (t == PackageType::ClipboardDataEnd)
            return Result::Done;
        if (++m_unexpected >= SmallClipboardMaxUnexpectedFrames)
        {
            m_failed = true;
            return Result::Aborted;
        }
        return Result::DispatchOther;
    }

    std::vector<Packet> ChunkShortcutsPayload(std::span<const uint8_t> payload, uint32_t des)
    {
        std::vector<Packet> packets;
        if (payload.size() > ShortcutsPayloadLimit)
            return packets;
        packets.reserve(payload.size() / DATA_SIZE + 2);
        for (size_t off = 0; off < payload.size(); off += DATA_SIZE)
        {
            Packet p(PackageType::ShortcutsData);
            p.SetDes(des);
            const size_t n = std::min(DATA_SIZE, payload.size() - off);
            std::copy_n(payload.begin() + static_cast<ptrdiff_t>(off), n, p.raw.begin() + 16);
            packets.push_back(p);
        }
        Packet end(PackageType::ShortcutsDataEnd);
        end.SetDes(des);
        end.SetPostAction(static_cast<uint32_t>(payload.size()));
        packets.push_back(end);
        return packets;
    }

    ShortcutsAssembler::ShortcutsAssembler(const Packet& first)
    {
        if (!Append(first))
            m_failed = true;
    }

    bool ShortcutsAssembler::Append(const Packet& p)
    {
        if (m_data.size() + DATA_SIZE > ShortcutsAssembleLimit)
            return false;
        m_data.insert(m_data.end(), p.raw.begin() + 16, p.raw.begin() + 16 + DATA_SIZE);
        return true;
    }

    ShortcutsAssembler::Result ShortcutsAssembler::Feed(const Packet& packet)
    {
        if (m_failed)
            return Result::Aborted;
        const PackageType t = packet.Type();
        if (t == PackageType::ShortcutsData)
        {
            if (!Append(packet))
            {
                m_failed = true;
                return Result::Aborted;
            }
            return Result::Appended;
        }
        if (t == PackageType::ShortcutsDataEnd)
        {
            const size_t exactLen = static_cast<size_t>(packet.PostActionValue());
            if (exactLen > m_data.size() || exactLen > ShortcutsPayloadLimit)
            {
                m_failed = true;
                return Result::Aborted;
            }
            m_data.resize(exactLen);
            return Result::Done;
        }
        if (++m_unexpected >= SmallClipboardMaxUnexpectedFrames)
        {
            m_failed = true;
            return Result::Aborted;
        }
        return Result::DispatchOther;
    }

    Packet MakeClipboardHeader(bool clientPush, uint32_t localMachineId, std::wstring_view localName, PostAction postAction) noexcept
    {
        Packet p(clientPush ? PackageType::ClipboardPush : PackageType::Clipboard);
        p.SetId(0);
        p.SetPostAction(static_cast<uint32_t>(postAction));
        p.SetSrc(localMachineId);
        p.SetMachineName(localName);
        return p;
    }

    ClipboardHeaderDecision EvaluateClipboardHeader(const Packet& received, const ClipboardHeaderContext& ctx)
    {
        ClipboardHeaderDecision d;
        const PackageType t = received.Type();
        const bool typeOk = t == PackageType::Clipboard || (ctx.isServer && t == PackageType::ClipboardPush);
        const uint32_t src = received.Src();
        const std::wstring name = received.MachineName();
        if (!typeOk || !(src != ID_NONE && src != ID_ALL) || src == ctx.localMachineId || name.empty())
            return d;
        if (!ctx.resolveName)
            return d;
        const auto resolved = ctx.resolveName(name);
        if (!resolved || *resolved != src)
            return d;
        if (!ctx.hasMessageConnection || !ctx.hasMessageConnection(src))
            return d;
        if (!ctx.isServer && !EqualsIgnoreCase(name, Trim(ctx.expectedRemoteName)))
            return d;
        d.accept = true;
        d.clientPush = ctx.isServer && t == PackageType::ClipboardPush;
        d.postAction = static_cast<PostAction>(received.PostActionValue());
        d.remoteId = src;
        d.remoteName = name;
        return d;
    }

    std::array<uint8_t, DataHeaderSize> EncodeDataHeader(int64_t length, std::wstring_view name)
    {
        std::array<uint8_t, DataHeaderSize> h{};
        std::wstring s = std::to_wstring(length) + L"*" + std::wstring(name);
        if (s.size() > DataHeaderSize / 2)
            s.resize(DataHeaderSize / 2);
        for (size_t i = 0; i < s.size(); ++i)
        {
            h[i * 2] = static_cast<uint8_t>(s[i] & 0xFF);
            h[i * 2 + 1] = static_cast<uint8_t>((s[i] >> 8) & 0xFF);
        }
        return h;
    }

    std::optional<DataHeader> ParseDataHeader(std::span<const uint8_t> header, int64_t maxLength)
    {
        std::wstring s = Utf16LeToWide(header);
        std::erase(s, L'\0');
        const size_t star = s.find(L'*');
        if (star == std::wstring::npos || star == 0)
            return std::nullopt;
        const std::wstring_view lenText(s.data(), star);
        int64_t length = 0;
        for (wchar_t c : lenText)
        {
            if (c < L'0' || c > L'9')
                return std::nullopt;
            if (length > (INT64_MAX - 9) / 10)
                return std::nullopt;
            length = length * 10 + (c - L'0');
        }
        if (length < 0 || length > maxLength)
            return std::nullopt;
        DataHeader d;
        d.length = length;
        d.name = s.substr(star + 1);
        return d;
    }

    std::wstring FolderNotSupportedNotice(std::wstring_view path)
    {
        return std::wstring(path) + L" - Folder is not supported, zip it first!";
    }

    std::wstring FileNotFoundNotice(std::wstring_view path)
    {
        return std::wstring(path) + L" not found!";
    }

    std::wstring FileTooBigNotice(std::wstring_view path)
    {
        return std::wstring(path) + L" - File too big (greater than 100MB), please drag and drop the file instead!";
    }

    std::optional<std::wstring> SanitizeReceivedFileName(std::wstring_view sentPath)
    {
        const size_t sep = sentPath.find_last_of(L"\\/");
        std::wstring_view name = sep == std::wstring_view::npos ? sentPath : sentPath.substr(sep + 1);
        if (name.empty() || name == L"." || name == L"..")
            return std::nullopt;
        for (wchar_t c : name)
        {
            if (c < 32 || std::wstring_view(L"\\/:*?\"<>|").find(c) != std::wstring_view::npos)
                return std::nullopt;
        }
        // Reserved device names (with or without extension).
        std::wstring_view stem = name.substr(0, name.find(L'.'));
        while (!stem.empty() && stem.back() == L' ')
            stem.remove_suffix(1);
        static constexpr std::wstring_view reserved[] = { L"CON", L"PRN", L"AUX", L"NUL", L"CONIN$", L"CONOUT$" };
        for (auto r : reserved)
            if (EqualsIgnoreCaseAscii(stem, r))
                return std::nullopt;
        if (stem.size() == 4 && (StartsWithIgnoreCaseAscii(stem, L"COM") || StartsWithIgnoreCaseAscii(stem, L"LPT")))
        {
            const wchar_t d = stem[3];
            if ((d >= L'0' && d <= L'9') || d == L'\u00B9' || d == L'\u00B2' || d == L'\u00B3')
                return std::nullopt;
        }
        return std::wstring(name);
    }

    std::wstring ReceivedFileDirectory(std::wstring_view desktopPath, PostAction postAction)
    {
        std::wstring dir(desktopPath);
        if (!dir.empty() && dir.back() != L'\\')
            dir += L'\\';
        dir += L"MouseWithoutBorders";
        if (postAction != PostAction::Desktop)
            dir += L"\\ScreenCaptures";
        return dir;
    }
}
