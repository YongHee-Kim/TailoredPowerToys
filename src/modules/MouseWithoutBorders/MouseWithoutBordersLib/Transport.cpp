#include "Transport.h"

#include <WinSock2.h>
#include <WS2tcpip.h>
#include <Windows.h>

#include <condition_variable>
#include <deque>
#include <mutex>

#pragma comment(lib, "ws2_32.lib")

namespace mwb
{
    ReadStatus ReadExact(IByteStream& stream, std::span<uint8_t> buffer)
    {
        size_t got = 0;
        while (got < buffer.size())
        {
            const ptrdiff_t n = stream.Read(buffer.subspan(got));
            if (n < 0)
                return ReadStatus::Error;
            if (n == 0)
                return got == 0 ? ReadStatus::Eof : ReadStatus::Error;
            got += static_cast<size_t>(n);
        }
        return ReadStatus::Ok;
    }

    // ---- Memory pipe ------------------------------------------------------------------------
    namespace
    {
        struct PipeDirection
        {
            std::deque<uint8_t> data;
            bool writerClosed = false; // EOF for reader once drained
            bool readerClosed = false; // writes fail
        };

        struct PipeShared
        {
            std::mutex mutex;
            std::condition_variable cv;
            PipeDirection dir[2]; // dir[0]: endpoint A -> B, dir[1]: B -> A
        };

        class PipeEnd final : public IByteStream
        {
        public:
            PipeEnd(std::shared_ptr<PipeShared> shared, int side) :
                m_shared(std::move(shared)), m_side(side)
            {
            }
            ~PipeEnd() override { Close(); }

            ptrdiff_t Read(std::span<uint8_t> buffer) override
            {
                if (buffer.empty())
                    return 0;
                std::unique_lock lock(m_shared->mutex);
                auto& in = m_shared->dir[1 - m_side];
                m_shared->cv.wait(lock, [&] { return !in.data.empty() || in.writerClosed || in.readerClosed; });
                if (in.readerClosed)
                    return -1;
                if (in.data.empty())
                    return 0;
                const size_t n = std::min(buffer.size(), in.data.size());
                for (size_t i = 0; i < n; ++i)
                {
                    buffer[i] = in.data.front();
                    in.data.pop_front();
                }
                return static_cast<ptrdiff_t>(n);
            }

            bool Write(std::span<const uint8_t> data) override
            {
                std::lock_guard lock(m_shared->mutex);
                auto& out = m_shared->dir[m_side];
                if (out.writerClosed || out.readerClosed)
                    return false;
                out.data.insert(out.data.end(), data.begin(), data.end());
                m_shared->cv.notify_all();
                return true;
            }

            void Close() override
            {
                std::lock_guard lock(m_shared->mutex);
                m_shared->dir[m_side].writerClosed = true;
                m_shared->dir[1 - m_side].readerClosed = true;
                m_shared->cv.notify_all();
            }

        private:
            std::shared_ptr<PipeShared> m_shared;
            int m_side;
        };
    }

    std::pair<std::unique_ptr<IByteStream>, std::unique_ptr<IByteStream>> CreateMemoryPipe()
    {
        auto shared = std::make_shared<PipeShared>();
        return { std::make_unique<PipeEnd>(shared, 0), std::make_unique<PipeEnd>(shared, 1) };
    }

    // ---- Winsock ----------------------------------------------------------------------------
    WinsockInit::WinsockInit()
    {
        WSADATA data{};
        m_ok = WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }

    WinsockInit::~WinsockInit()
    {
        if (m_ok)
            WSACleanup();
    }

    static_assert(sizeof(SOCKET) == sizeof(SocketHandle));

    bool SetReceiveTimeout(SocketHandle s, int milliseconds) noexcept
    {
        const DWORD v = static_cast<DWORD>(milliseconds);
        return setsockopt(static_cast<SOCKET>(s), SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&v), sizeof(v)) == 0;
    }

    bool ConfigureSocket(SocketHandle h, SocketKind kind) noexcept
    {
        const SOCKET s = static_cast<SOCKET>(h);
        const BOOL noDelay = TRUE;
        bool ok = setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&noDelay), sizeof(noDelay)) == 0;
        const int buf = kind == SocketKind::Message ? MessageSocketBufferSize : ClipboardSocketBufferSize;
        ok &= setsockopt(s, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&buf), sizeof(buf)) == 0;
        ok &= setsockopt(s, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&buf), sizeof(buf)) == 0;
        const DWORD sendTimeout = kind == SocketKind::Message ? MessageSendTimeoutMs : ClipboardSocketTimeoutMs;
        ok &= setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&sendTimeout), sizeof(sendTimeout)) == 0;
        ok &= SetReceiveTimeout(h, kind == SocketKind::Message ? ConnectTimeoutMs : ClipboardSocketTimeoutMs);
        return ok;
    }

    SocketStream::SocketStream(SocketHandle s) noexcept :
        m_socket(s)
    {
    }

    SocketStream::~SocketStream()
    {
        Close();
    }

    ptrdiff_t SocketStream::Read(std::span<uint8_t> buffer)
    {
        if (m_socket == InvalidSocketHandle)
            return -1;
        if (buffer.empty())
            return 0;
        const int len = static_cast<int>(std::min<size_t>(buffer.size(), 1 << 30));
        const int n = recv(static_cast<SOCKET>(m_socket), reinterpret_cast<char*>(buffer.data()), len, 0);
        if (n == SOCKET_ERROR)
            return -1;
        return n;
    }

    bool SocketStream::Write(std::span<const uint8_t> data)
    {
        if (m_socket == InvalidSocketHandle)
            return false;
        size_t sent = 0;
        while (sent < data.size())
        {
            const int len = static_cast<int>(std::min<size_t>(data.size() - sent, 1 << 30));
            const int n = send(static_cast<SOCKET>(m_socket), reinterpret_cast<const char*>(data.data() + sent), len, 0);
            if (n == SOCKET_ERROR || n <= 0)
                return false;
            sent += static_cast<size_t>(n);
        }
        return true;
    }

    void SocketStream::Close()
    {
        const SocketHandle s = std::exchange(m_socket, InvalidSocketHandle);
        if (s != InvalidSocketHandle)
        {
            shutdown(static_cast<SOCKET>(s), SD_BOTH);
            closesocket(static_cast<SOCKET>(s));
        }
    }

    std::wstring SocketStream::RemoteAddress() const
    {
        sockaddr_storage addr{};
        int len = sizeof(addr);
        if (getpeername(static_cast<SOCKET>(m_socket), reinterpret_cast<sockaddr*>(&addr), &len) != 0)
            return {};
        wchar_t text[INET6_ADDRSTRLEN + 1]{};
        DWORD textLen = INET6_ADDRSTRLEN;
        if (WSAAddressToStringW(reinterpret_cast<sockaddr*>(&addr), static_cast<DWORD>(len), nullptr, text, &textLen) != 0)
            return {};
        std::wstring s(text);
        // Strip ":port" from IPv4 "a.b.c.d:port" form.
        if (addr.ss_family == AF_INET)
        {
            if (auto pos = s.rfind(L':'); pos != std::wstring::npos)
                s.resize(pos);
        }
        return s;
    }

    SocketHandle ConnectTcp(std::wstring_view host, uint16_t port, int timeoutMs) noexcept
    {
        try
        {
            ADDRINFOW hints{};
            hints.ai_family = AF_UNSPEC;
            hints.ai_socktype = SOCK_STREAM;
            hints.ai_protocol = IPPROTO_TCP;
            ADDRINFOW* result = nullptr;
            const std::wstring hostStr(host);
            const std::wstring portStr = std::to_wstring(port);
            if (GetAddrInfoW(hostStr.c_str(), portStr.c_str(), &hints, &result) != 0 || !result)
                return InvalidSocketHandle;

            SOCKET connected = INVALID_SOCKET;
            for (ADDRINFOW* ai = result; ai && connected == INVALID_SOCKET; ai = ai->ai_next)
            {
                SOCKET s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
                if (s == INVALID_SOCKET)
                    continue;
                u_long nonBlocking = 1;
                ioctlsocket(s, FIONBIO, &nonBlocking);
                if (connect(s, ai->ai_addr, static_cast<int>(ai->ai_addrlen)) == SOCKET_ERROR && WSAGetLastError() != WSAEWOULDBLOCK)
                {
                    closesocket(s);
                    continue;
                }
                WSAPOLLFD pfd{};
                pfd.fd = s;
                pfd.events = POLLWRNORM;
                const int r = WSAPoll(&pfd, 1, timeoutMs);
                int err = 0;
                int errLen = sizeof(err);
                if (r == 1 && (pfd.revents & (POLLERR | POLLHUP)) == 0 &&
                    getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&err), &errLen) == 0 && err == 0)
                {
                    nonBlocking = 0;
                    ioctlsocket(s, FIONBIO, &nonBlocking);
                    connected = s;
                }
                else
                {
                    closesocket(s);
                }
            }
            FreeAddrInfoW(result);
            return connected == INVALID_SOCKET ? InvalidSocketHandle : static_cast<SocketHandle>(connected);
        }
        catch (...)
        {
            return InvalidSocketHandle;
        }
    }

    TcpListener::~TcpListener()
    {
        Close();
    }

    bool TcpListener::Listen(uint16_t port, int backlog) noexcept
    {
        Close();
        SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s == INVALID_SOCKET)
            return false;
        const BOOL exclusive = TRUE;
        setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof(exclusive));
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
        addr.sin_port = htons(port);
        if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 || listen(s, backlog) != 0)
        {
            closesocket(s);
            return false;
        }
        m_socket = static_cast<SocketHandle>(s);
        return true;
    }

    SocketHandle TcpListener::Accept() noexcept
    {
        if (m_socket == InvalidSocketHandle)
            return InvalidSocketHandle;
        const SOCKET c = accept(static_cast<SOCKET>(m_socket), nullptr, nullptr);
        return c == INVALID_SOCKET ? InvalidSocketHandle : static_cast<SocketHandle>(c);
    }

    void TcpListener::Close() noexcept
    {
        const SocketHandle s = std::exchange(m_socket, InvalidSocketHandle);
        if (s != InvalidSocketHandle)
            closesocket(static_cast<SOCKET>(s));
    }

    std::optional<std::wstring> LookupName2Ip(std::wstring_view mappings, std::wstring_view machineName)
    {
        const std::wstring_view target = Trim(machineName);
        if (target.empty())
            return std::nullopt;
        size_t pos = 0;
        while (pos <= mappings.size())
        {
            size_t end = mappings.find(L'\n', pos);
            if (end == std::wstring_view::npos)
                end = mappings.size();
            std::wstring_view line = Trim(mappings.substr(pos, end - pos));
            const size_t sp = line.find_first_of(L" \t");
            if (sp != std::wstring_view::npos)
            {
                const std::wstring_view name = Trim(line.substr(0, sp));
                const std::wstring_view ip = Trim(line.substr(sp + 1));
                if (!ip.empty() && EqualsIgnoreCase(name, target))
                    return std::wstring(ip);
            }
            pos = end + 1;
        }
        return std::nullopt;
    }
}
