#include "pch.h"

#include "ClipboardSync.h"

#include "ImageCodec.h"
#include "RuntimeLogic.h"

#include <common/logger/logger.h>

namespace mwbrt
{
    namespace
    {
        constexpr size_t kFileChunk = 64 * 1024;

        UINT RtfFormat() noexcept
        {
            static const UINT f = RegisterClipboardFormatW(L"Rich Text Format");
            return f;
        }
        UINT HtmlFormat() noexcept
        {
            static const UINT f = RegisterClipboardFormatW(L"HTML Format");
            return f;
        }
        UINT PngFormat() noexcept
        {
            static const UINT f = RegisterClipboardFormatW(L"PNG");
            return f;
        }

        // RAII OpenClipboard with a few retries (another process may hold it briefly).
        class ClipboardScope
        {
        public:
            explicit ClipboardScope(HWND owner) noexcept
            {
                for (int i = 0; i < 10 && !m_open; ++i)
                {
                    m_open = OpenClipboard(owner) != FALSE;
                    if (!m_open)
                    {
                        Sleep(20);
                    }
                }
            }
            ~ClipboardScope()
            {
                if (m_open)
                {
                    CloseClipboard();
                }
            }
            ClipboardScope(const ClipboardScope&) = delete;
            ClipboardScope& operator=(const ClipboardScope&) = delete;
            bool Ok() const noexcept { return m_open; }

        private:
            bool m_open = false;
        };

        std::optional<mwb::Bytes> ReadGlobal(UINT format)
        {
            HANDLE h = GetClipboardData(format);
            if (h == nullptr)
            {
                return std::nullopt;
            }
            const SIZE_T size = GlobalSize(h);
            const void* p = GlobalLock(h);
            if (p == nullptr)
            {
                return std::nullopt;
            }
            mwb::Bytes out(size);
            if (size != 0)
            {
                memcpy(out.data(), p, size);
            }
            GlobalUnlock(h);
            return out;
        }

        bool SetGlobal(UINT format, const void* data, size_t size)
        {
            wil::unique_hglobal mem(GlobalAlloc(GMEM_MOVEABLE, size == 0 ? 1 : size));
            if (!mem)
            {
                return false;
            }
            void* p = GlobalLock(mem.get());
            if (p == nullptr)
            {
                return false;
            }
            if (size != 0)
            {
                memcpy(p, data, size);
            }
            GlobalUnlock(mem.get());
            if (SetClipboardData(format, mem.get()) == nullptr)
            {
                return false;
            }
            mem.release(); // owned by the clipboard now
            return true;
        }

        std::wstring BytesToWideZ(const mwb::Bytes& bytes, UINT codePage)
        {
            size_t len = 0;
            while (len < bytes.size() && bytes[len] != 0)
            {
                ++len;
            }
            if (len == 0 || len > INT32_MAX)
            {
                return {};
            }
            const char* src = reinterpret_cast<const char*>(bytes.data());
            const int n = MultiByteToWideChar(codePage, 0, src, static_cast<int>(len), nullptr, 0);
            if (n <= 0)
            {
                return {};
            }
            std::wstring out(static_cast<size_t>(n), L'\0');
            MultiByteToWideChar(codePage, 0, src, static_cast<int>(len), out.data(), n);
            return out;
        }

        std::string WideToCodePage(std::wstring_view s, UINT codePage)
        {
            if (s.empty() || s.size() > INT32_MAX)
            {
                return {};
            }
            const int n = WideCharToMultiByte(codePage, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
            if (n <= 0)
            {
                return {};
            }
            std::string out(static_cast<size_t>(n), '\0');
            WideCharToMultiByte(codePage, 0, s.data(), static_cast<int>(s.size()), out.data(), n, nullptr, nullptr);
            return out;
        }

        constexpr size_t Fingerprint(std::span<const uint8_t> data, size_t salt)
        {
            // FNV-1a.
            uint64_t h = 1469598103934665603ull ^ salt;
            for (const auto b : data)
            {
                h ^= b;
                h *= 1099511628211ull;
            }
            return static_cast<size_t>(h);
        }

        std::wstring DesktopPath()
        {
            wil::unique_cotaskmem_string path;
            if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &path)) && path)
            {
                return path.get();
            }
            return {};
        }

        std::optional<CapturedClipboard> MakeCaptured(mwb::Bytes payload, mwb::PackageType smallType, BulkData::Kind kind, size_t salt)
        {
            CapturedClipboard c;
            c.fingerprint = Fingerprint(payload, salt);
            if (payload.size() <= mwb::SmallClipboardLimit)
            {
                c.smallType = smallType;
                c.smallPayload = std::move(payload);
            }
            else
            {
                if (payload.size() > static_cast<size_t>(mwb::MaxClipboardMemoryPayload))
                {
                    return std::nullopt;
                }
                auto bulk = std::make_shared<BulkData>();
                bulk->kind = kind;
                bulk->bytes = std::move(payload);
                c.bulk = std::move(bulk);
            }
            return c;
        }

        // Reads exactly `size` bytes; false on error/EOF.
        bool ReadAll(mwb::AuthenticatedStream& stream, std::span<uint8_t> buffer)
        {
            return mwb::ReadExact(stream, buffer) == mwb::ReadStatus::Ok;
        }

        bool ExpectEof(mwb::AuthenticatedStream& stream)
        {
            std::array<uint8_t, 16> tmp{};
            return stream.Read(tmp) == 0;
        }
    }

    ClipboardSync::ClipboardSync(IClipboardHost& host) :
        m_host(host)
    {
    }

    ClipboardSync::~ClipboardSync()
    {
        Stop(0);
    }

    void ClipboardSync::Stop(unsigned totalMs)
    {
        m_stopping.store(true);
        {
            std::scoped_lock l(m_streamsLock);
            for (auto* s : m_activeStreams)
            {
                s->Close();
            }
        }
        m_workers.JoinAll(totalMs);
        m_stopping.store(false);
    }

    void ClipboardSync::HandleServerSocket(mwb::SocketHandle socket)
    {
        if (m_stopping.load())
        {
            closesocket(static_cast<SOCKET>(socket));
            return;
        }
        m_workers.Spawn([this, socket]() { RunServer(socket); });
    }

    void ClipboardSync::Pull(std::wstring holderName, uint32_t holderId)
    {
        m_workers.Spawn([this, name = std::move(holderName), holderId]() { RunClient(name, false, holderId); });
    }

    void ClipboardSync::Push(std::wstring requesterName)
    {
        m_workers.Spawn([this, name = std::move(requesterName)]() { RunClient(name, true, std::nullopt); });
    }

    void ClipboardSync::RunServer(mwb::SocketHandle socket)
    {
        mwb::ConfigureSocket(socket, mwb::SocketKind::Clipboard);
        mwb::AuthenticatedStream stream(std::make_unique<mwb::SocketStream>(socket));
        {
            std::scoped_lock l(m_streamsLock);
            m_activeStreams.push_back(&stream);
        }
        auto unregister = wil::scope_exit([&] {
            std::scoped_lock l(m_streamsLock);
            std::erase(m_activeStreams, &stream);
        });

        const auto err = stream.Open(m_host.ClipKey(), false, mwb::Channel::Clipboard);
        if (err != mwb::AuthError::None)
        {
            Logger::warn(L"MWB: clipboard handshake failed: {}", mwb::AuthErrorMessage(err));
            return;
        }
        const uint32_t localId = m_host.ClipLocalId();
        const mwb::Packet mine = mwb::MakeClipboardHeader(false, localId, m_host.ClipLocalName());
        if (!stream.Write(mine.Bytes()) || !stream.Flush())
        {
            return;
        }
        mwb::Packet theirs;
        if (!ReadAll(stream, theirs.raw))
        {
            return;
        }
        mwb::ClipboardHeaderContext ctx;
        ctx.isServer = true;
        ctx.localMachineId = localId;
        ctx.resolveName = [this](std::wstring_view n) { return m_host.ClipResolvePoolName(n); };
        ctx.hasMessageConnection = [this](uint32_t id) { return m_host.ClipHasMessageConnection(id); };
        const auto decision = mwb::EvaluateClipboardHeader(theirs, ctx);
        if (!decision.accept)
        {
            Logger::warn(L"MWB: clipboard header from '{}' rejected", theirs.MachineName());
            return;
        }

        if (decision.clientPush)
        {
            // Client sends; we only receive.
            if (!stream.CompleteWriting())
            {
                return;
            }
            ReceiveBulk(stream, decision.postAction);
        }
        else
        {
            if (!ExpectEof(stream))
            {
                return;
            }
            SendBulk(stream);
        }
        stream.Close();
    }

    void ClipboardSync::RunClient(const std::wstring& remoteName, bool clientPush, std::optional<uint32_t> holderIdForRetry)
    {
        const std::wstring target = ResolveConnectTarget(m_host.ClipName2Ip(), remoteName);
        const mwb::SocketHandle socket = mwb::ConnectTcp(target, m_host.ClipPort(), mwb::ClipboardSocketTimeoutMs);
        if (socket == mwb::InvalidSocketHandle)
        {
            Logger::warn(L"MWB: cannot connect to clipboard port of {}", remoteName);
            if (holderIdForRetry && !m_stopping.load())
            {
                m_host.ClipPullFailed(*holderIdForRetry);
            }
            return;
        }
        mwb::ConfigureSocket(socket, mwb::SocketKind::Clipboard);
        mwb::AuthenticatedStream stream(std::make_unique<mwb::SocketStream>(socket));
        {
            std::scoped_lock l(m_streamsLock);
            m_activeStreams.push_back(&stream);
        }
        auto unregister = wil::scope_exit([&] {
            std::scoped_lock l(m_streamsLock);
            std::erase(m_activeStreams, &stream);
        });

        const auto err = stream.Open(m_host.ClipKey(), true, mwb::Channel::Clipboard);
        if (err != mwb::AuthError::None)
        {
            Logger::warn(L"MWB: clipboard handshake with {} failed: {}", remoteName, mwb::AuthErrorMessage(err));
            return;
        }
        const uint32_t localId = m_host.ClipLocalId();
        const mwb::PostAction postAction = mwb::PostAction::Desktop;
        const mwb::Packet mine = mwb::MakeClipboardHeader(clientPush, localId, m_host.ClipLocalName(), postAction);
        if (!stream.Write(mine.Bytes()) || !stream.Flush())
        {
            return;
        }
        mwb::Packet theirs;
        if (!ReadAll(stream, theirs.raw))
        {
            return;
        }
        mwb::ClipboardHeaderContext ctx;
        ctx.isServer = false;
        ctx.localMachineId = localId;
        ctx.expectedRemoteName = remoteName;
        ctx.resolveName = [this](std::wstring_view n) { return m_host.ClipResolvePoolName(n); };
        ctx.hasMessageConnection = [this](uint32_t id) { return m_host.ClipHasMessageConnection(id); };
        const auto decision = mwb::EvaluateClipboardHeader(theirs, ctx);
        if (!decision.accept)
        {
            Logger::warn(L"MWB: clipboard header from {} rejected", remoteName);
            return;
        }

        if (clientPush)
        {
            if (!ExpectEof(stream))
            {
                return;
            }
            SendBulk(stream);
        }
        else
        {
            if (!stream.CompleteWriting())
            {
                return;
            }
            ReceiveBulk(stream, postAction);
        }
        stream.Close();
    }

    bool ClipboardSync::SendBulk(mwb::AuthenticatedStream& stream)
    {
        const auto bulk = m_host.ClipCurrentBulk();
        if (!bulk)
        {
            return stream.CompleteWriting();
        }
        switch (bulk->kind)
        {
        case BulkData::Kind::Notice:
        {
            const auto header = mwb::EncodeDataHeader(0, bulk->path);
            return stream.Write(header) && stream.CompleteWriting();
        }
        case BulkData::Kind::Text:
        case BulkData::Kind::Image:
        {
            const auto header = mwb::EncodeDataHeader(static_cast<int64_t>(bulk->bytes.size()), bulk->kind == BulkData::Kind::Text ? L"text" : L"image");
            return stream.Write(header) && stream.Write(bulk->bytes) && stream.CompleteWriting();
        }
        case BulkData::Kind::File:
        default:
        {
            wil::unique_hfile file(CreateFileW(bulk->path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
            LARGE_INTEGER size{};
            if (!file || !GetFileSizeEx(file.get(), &size))
            {
                const auto header = mwb::EncodeDataHeader(0, mwb::FileNotFoundNotice(bulk->path));
                return stream.Write(header) && stream.CompleteWriting();
            }
            if (size.QuadPart > mwb::MAX_CLIPBOARD_FILE_SIZE)
            {
                const auto header = mwb::EncodeDataHeader(0, mwb::FileTooBigNotice(bulk->path));
                return stream.Write(header) && stream.CompleteWriting();
            }
            const auto header = mwb::EncodeDataHeader(size.QuadPart, bulk->path);
            if (!stream.Write(header))
            {
                return false;
            }
            std::vector<uint8_t> buf(kFileChunk);
            int64_t remaining = size.QuadPart;
            while (remaining > 0 && !m_stopping.load())
            {
                const DWORD want = static_cast<DWORD>(std::min<int64_t>(remaining, static_cast<int64_t>(buf.size())));
                DWORD got = 0;
                if (!ReadFile(file.get(), buf.data(), want, &got, nullptr) || got == 0)
                {
                    return false; // peer sees a short payload and discards it
                }
                if (!stream.Write(std::span<const uint8_t>(buf.data(), got)))
                {
                    return false;
                }
                remaining -= got;
            }
            return remaining == 0 && stream.CompleteWriting();
        }
        }
    }

    bool ClipboardSync::ReceiveBulk(mwb::AuthenticatedStream& stream, mwb::PostAction postAction)
    {
        std::unique_lock receive(m_receiveLock, std::defer_lock);
        if (!receive.try_lock_for(std::chrono::milliseconds(mwb::ClipboardReceiveWaitMs)))
        {
            Logger::warn("MWB: another clipboard receive is in progress; rejecting");
            return false;
        }

        std::array<uint8_t, mwb::DataHeaderSize> headerBytes{};
        if (!ReadAll(stream, headerBytes))
        {
            return false;
        }
        const auto header = mwb::ParseDataHeader(headerBytes, mwb::MAX_CLIPBOARD_FILE_SIZE);
        if (!header)
        {
            Logger::warn("MWB: invalid clipboard data header");
            return false;
        }

        if (header->IsText() || header->IsImage())
        {
            if (header->length > mwb::MaxClipboardMemoryPayload)
            {
                return false;
            }
            mwb::Bytes data(static_cast<size_t>(header->length));
            if (!ReadAll(stream, data) || !ExpectEof(stream))
            {
                return false;
            }
            auto payload = std::make_unique<ClipboardPayload>();
            if (header->IsText())
            {
                auto text = mwb::DecodeTextClipboard(data);
                if (!text || text->Empty())
                {
                    return false;
                }
                payload->kind = ClipboardPayload::Kind::Text;
                payload->text = std::move(*text);
            }
            else
            {
                auto dib = PngToDib(data);
                if (!dib)
                {
                    return false;
                }
                payload->kind = ClipboardPayload::Kind::Image;
                payload->dib = std::move(*dib);
                payload->png = std::move(data);
            }
            m_host.ClipReceived(std::move(payload));
            return true;
        }

        if (header->length == 0)
        {
            // Error notice from the sender (folder / not found / too big).
            ExpectEof(stream);
            m_host.ClipNotice(header->name);
            return false;
        }

        if (!m_host.ClipTransferFileEnabled())
        {
            return false;
        }
        const auto fileName = mwb::SanitizeReceivedFileName(header->name);
        const std::wstring desktop = DesktopPath();
        if (!fileName || desktop.empty())
        {
            Logger::warn(L"MWB: rejected received file name '{}'", header->name);
            return false;
        }
        const std::filesystem::path dir = mwb::ReceivedFileDirectory(desktop, postAction);
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        const std::filesystem::path finalPath = dir / *fileName;
        std::filesystem::path tempPath = finalPath;
        tempPath += L".mwbpart";

        bool ok = false;
        {
            wil::unique_hfile file(CreateFileW(tempPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
            if (!file)
            {
                return false;
            }
            std::vector<uint8_t> buf(kFileChunk);
            int64_t remaining = header->length;
            ok = true;
            while (remaining > 0)
            {
                const size_t want = static_cast<size_t>(std::min<int64_t>(remaining, static_cast<int64_t>(buf.size())));
                if (!ReadAll(stream, std::span<uint8_t>(buf.data(), want)))
                {
                    ok = false;
                    break;
                }
                DWORD written = 0;
                if (!WriteFile(file.get(), buf.data(), static_cast<DWORD>(want), &written, nullptr) || written != want)
                {
                    ok = false;
                    break;
                }
                remaining -= static_cast<int64_t>(want);
            }
            ok = ok && ExpectEof(stream);
        }
        if (!ok || !MoveFileExW(tempPath.c_str(), finalPath.c_str(), MOVEFILE_REPLACE_EXISTING))
        {
            DeleteFileW(tempPath.c_str());
            Logger::warn(L"MWB: receiving file '{}' failed", finalPath.wstring());
            return false;
        }
        auto payload = std::make_unique<ClipboardPayload>();
        payload->kind = ClipboardPayload::Kind::File;
        payload->filePath = finalPath.wstring();
        m_host.ClipReceived(std::move(payload));
        return true;
    }

    std::optional<CapturedClipboard> ClipboardSync::Capture(HWND owner, bool transferFile)
    {
        ClipboardScope scope(owner);
        if (!scope.Ok())
        {
            return std::nullopt;
        }

        // Files (single non-directory file <= 100 MiB).
        if (transferFile && IsClipboardFormatAvailable(CF_HDROP))
        {
            HANDLE h = GetClipboardData(CF_HDROP);
            if (h != nullptr)
            {
                const auto drop = static_cast<HDROP>(h);
                const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
                if (count == 1)
                {
                    std::wstring path(MAX_PATH * 4, L'\0');
                    const UINT len = DragQueryFileW(drop, 0, path.data(), static_cast<UINT>(path.size()));
                    path.resize(len);
                    auto bulk = std::make_shared<BulkData>();
                    WIN32_FILE_ATTRIBUTE_DATA fad{};
                    if (len != 0 && GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad))
                    {
                        const int64_t size = (static_cast<int64_t>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
                        if ((fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
                        {
                            bulk->kind = BulkData::Kind::Notice;
                            bulk->path = mwb::FolderNotSupportedNotice(path);
                        }
                        else if (size > mwb::MAX_CLIPBOARD_FILE_SIZE)
                        {
                            bulk->kind = BulkData::Kind::Notice;
                            bulk->path = mwb::FileTooBigNotice(path);
                        }
                        else
                        {
                            bulk->kind = BulkData::Kind::File;
                            bulk->path = path;
                        }
                        CapturedClipboard c;
                        c.fingerprint = Fingerprint(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(path.data()), path.size() * sizeof(wchar_t)), 3);
                        c.bulk = std::move(bulk);
                        return c;
                    }
                }
                // Multiple files: not supported upstream without drag & drop (deferred); fall through to text.
            }
        }

        // Text formats.
        mwb::TextClipboard text;
        if (IsClipboardFormatAvailable(CF_UNICODETEXT))
        {
            if (auto bytes = ReadGlobal(CF_UNICODETEXT))
            {
                std::wstring s = mwb::Utf16LeToWide(*bytes);
                if (const auto nul = s.find(L'\0'); nul != std::wstring::npos)
                {
                    s.resize(nul);
                }
                if (!s.empty())
                {
                    text.unicodeText = std::move(s);
                }
            }
        }
        if (IsClipboardFormatAvailable(RtfFormat()))
        {
            if (auto bytes = ReadGlobal(RtfFormat()))
            {
                auto s = BytesToWideZ(*bytes, CP_ACP);
                if (!s.empty())
                {
                    text.rtf = std::move(s);
                }
            }
        }
        if (IsClipboardFormatAvailable(HtmlFormat()))
        {
            if (auto bytes = ReadGlobal(HtmlFormat()))
            {
                auto s = BytesToWideZ(*bytes, CP_UTF8);
                if (!s.empty())
                {
                    text.html = std::move(s);
                }
            }
        }
        if (!text.Empty())
        {
            return MakeCaptured(mwb::EncodeTextClipboard(text), mwb::PackageType::ClipboardText, BulkData::Kind::Text, 1);
        }

        // Images.
        const UINT dibFormat = IsClipboardFormatAvailable(CF_DIBV5) ? CF_DIBV5 : (IsClipboardFormatAvailable(CF_DIB) ? CF_DIB : 0);
        if (dibFormat != 0)
        {
            if (auto dib = ReadGlobal(dibFormat))
            {
                if (auto png = DibToPng(*dib))
                {
                    return MakeCaptured(std::move(*png), mwb::PackageType::ClipboardImage, BulkData::Kind::Image, 2);
                }
            }
        }
        return std::nullopt;
    }

    bool ClipboardSync::Apply(HWND owner, const ClipboardPayload& payload)
    {
        ClipboardScope scope(owner);
        if (!scope.Ok())
        {
            return false;
        }
        EmptyClipboard();
        bool ok = false;
        switch (payload.kind)
        {
        case ClipboardPayload::Kind::Text:
            if (payload.text.unicodeText)
            {
                const auto& s = *payload.text.unicodeText;
                ok = SetGlobal(CF_UNICODETEXT, s.c_str(), (s.size() + 1) * sizeof(wchar_t)) || ok;
            }
            if (payload.text.rtf)
            {
                const auto s = WideToCodePage(*payload.text.rtf, CP_ACP);
                ok = SetGlobal(RtfFormat(), s.c_str(), s.size() + 1) || ok;
            }
            if (payload.text.html)
            {
                const auto s = WideToCodePage(*payload.text.html, CP_UTF8);
                ok = SetGlobal(HtmlFormat(), s.c_str(), s.size() + 1) || ok;
            }
            break;
        case ClipboardPayload::Kind::Image:
            ok = SetGlobal(CF_DIB, payload.dib.data(), payload.dib.size());
            if (!payload.png.empty())
            {
                SetGlobal(PngFormat(), payload.png.data(), payload.png.size());
            }
            break;
        case ClipboardPayload::Kind::File:
        default:
        {
            // DROPFILES + double-NUL terminated wide path list.
            const size_t chars = payload.filePath.size() + 2;
            std::vector<uint8_t> buf(sizeof(DROPFILES) + chars * sizeof(wchar_t), 0);
            DROPFILES df{};
            df.pFiles = sizeof(DROPFILES);
            df.fWide = TRUE;
            memcpy(buf.data(), &df, sizeof(df));
            memcpy(buf.data() + sizeof(DROPFILES), payload.filePath.c_str(), payload.filePath.size() * sizeof(wchar_t));
            ok = SetGlobal(CF_HDROP, buf.data(), buf.size());
            break;
        }
        }
        return ok;
    }
}
