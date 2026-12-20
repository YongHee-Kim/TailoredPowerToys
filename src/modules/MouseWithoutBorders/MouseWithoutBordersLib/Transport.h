#pragma once

// Byte-stream abstraction, in-memory pipe (tests), and Winsock TCP wrappers.

#include "Common.h"

#include <memory>
#include <utility>

namespace mwb
{
    // Default ports and socket parameters (§1).
    constexpr uint16_t DefaultTcpPort = 15100;        // clipboard/bulk channel; message channel = port + 1
    constexpr int MessageSocketBufferSize = 32 * 10000;
    constexpr int MessageSendTimeoutMs = 500;
    constexpr int ConnectTimeoutMs = 60000;           // CONNECT_TIMEOUT
    constexpr int ClipboardSocketTimeoutMs = 30000;
    constexpr int ClipboardSocketBufferSize = 1024000;
    constexpr int HandshakeTimeoutMs = 10000;

    class IByteStream
    {
    public:
        virtual ~IByteStream() = default;
        // Reads up to buffer.size() bytes. Returns >0 bytes read, 0 on EOF, <0 on error.
        virtual ptrdiff_t Read(std::span<uint8_t> buffer) = 0;
        // Writes all bytes. Returns false on error.
        virtual bool Write(std::span<const uint8_t> data) = 0;
        virtual bool Flush() { return true; }
        // Closes the stream; unblocks pending reads (they return error/EOF).
        virtual void Close() = 0;
    };

    enum class ReadStatus
    {
        Ok,
        Eof,   // clean EOF before the first byte
        Error, // I/O error, or EOF in the middle of the buffer (short read)
    };

    // Reads exactly buffer.size() bytes.
    ReadStatus ReadExact(IByteStream& stream, std::span<uint8_t> buffer);

    // ---- In-memory duplex pipe -----------------------------------------------------------------
    // Returns two connected endpoints: bytes written to .first are read from .second and vice versa.
    // Close() on one endpoint: the peer reads EOF after draining, and peer writes fail.
    std::pair<std::unique_ptr<IByteStream>, std::unique_ptr<IByteStream>> CreateMemoryPipe();

    // ---- Winsock ------------------------------------------------------------------------------
    // RAII WSAStartup/WSACleanup.
    class WinsockInit
    {
    public:
        WinsockInit();
        ~WinsockInit();
        WinsockInit(const WinsockInit&) = delete;
        WinsockInit& operator=(const WinsockInit&) = delete;
        bool Ok() const noexcept { return m_ok; }

    private:
        bool m_ok = false;
    };

    using SocketHandle = uintptr_t; // SOCKET
    constexpr SocketHandle InvalidSocketHandle = ~static_cast<SocketHandle>(0);

    enum class SocketKind
    {
        Message,
        Clipboard,
    };

    // Applies §1 socket options (TCP_NODELAY, buffers, timeouts).
    bool ConfigureSocket(SocketHandle s, SocketKind kind) noexcept;
    bool SetReceiveTimeout(SocketHandle s, int milliseconds) noexcept;

    // Owns a connected TCP socket.
    class SocketStream final : public IByteStream
    {
    public:
        explicit SocketStream(SocketHandle s) noexcept;
        ~SocketStream() override;
        SocketStream(const SocketStream&) = delete;
        SocketStream& operator=(const SocketStream&) = delete;

        ptrdiff_t Read(std::span<uint8_t> buffer) override;
        bool Write(std::span<const uint8_t> data) override;
        void Close() override;
        SocketHandle Handle() const noexcept { return m_socket; }
        // Remote IPv4/IPv6 address as text (empty on failure).
        std::wstring RemoteAddress() const;

    private:
        SocketHandle m_socket;
    };

    // Connects to host:port (DNS name or literal IP) with a timeout. Returns InvalidSocketHandle on failure.
    SocketHandle ConnectTcp(std::wstring_view host, uint16_t port, int timeoutMs) noexcept;

    // Listener bound to INADDR_ANY:port.
    class TcpListener
    {
    public:
        TcpListener() = default;
        ~TcpListener();
        TcpListener(const TcpListener&) = delete;
        TcpListener& operator=(const TcpListener&) = delete;

        bool Listen(uint16_t port, int backlog = 16) noexcept;
        // Blocks until a connection is accepted or the listener is closed.
        SocketHandle Accept() noexcept;
        void Close() noexcept;
        bool IsListening() const noexcept { return m_socket != InvalidSocketHandle; }

    private:
        SocketHandle m_socket = InvalidSocketHandle;
    };

    // Name2IP mapping (§6): lines "<name> <ip>" separated by \r\n. Returns the IP for name (case-insensitive).
    std::optional<std::wstring> LookupName2Ip(std::wstring_view mappings, std::wstring_view machineName);
}
