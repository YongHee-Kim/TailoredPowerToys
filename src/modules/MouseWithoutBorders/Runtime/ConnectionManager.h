#pragma once

// Message-channel networking (protocol spec §1, §5, §6): listeners on TCPPort+1 (message) and
// TCPPort (clipboard, handed to ClipboardSync), outbound connects to matrix machines, per-connection
// reader threads, a single ordered sender thread, routing by Des, duplicate suppression and small
// clipboard reassembly.

#include <MouseWithoutBordersLib.h>

#include <atomic>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace mwbrt
{
    struct NetConfig
    {
        std::wstring key; // normalized pairing key
        uint32_t magic = 0;
        uint16_t port = mwb::DefaultTcpPort;
        uint32_t localId = 0;
        std::wstring localName;
        bool generatedKey = false;
        std::wstring name2Ip;
    };

    class INetEvents
    {
    public:
        virtual ~INetEvents() = default;
        // Called on connection reader threads.
        virtual void OnPacket(const mwb::Packet& packet, uint32_t peerId) = 0;
        virtual void OnSmallClipboard(mwb::PackageType type, mwb::Bytes data, uint32_t peerId) = 0;
        virtual void OnShortcutsData(mwb::Bytes data, uint32_t peerId) = 0;
        virtual void OnPeerIdentified(uint32_t peerId, const std::wstring& peerName) = 0;
        virtual void OnPeerDisconnected(uint32_t peerId) = 0;
        virtual void OnAuthFailure(mwb::AuthError error, const std::wstring& peer) = 0;
        // Accepted connection on the clipboard port; the callee owns the socket.
        virtual void OnClipboardSocket(mwb::SocketHandle socket) = 0;
    };

    struct PeerStatus
    {
        uint32_t id = 0;
        std::wstring name;
        bool isClient = false;
    };

    class ConnectionManager
    {
    public:
        explicit ConnectionManager(INetEvents& events);
        ~ConnectionManager();
        ConnectionManager(const ConnectionManager&) = delete;
        ConnectionManager& operator=(const ConnectionManager&) = delete;

        void SeedPackageId(int32_t seed) noexcept;
        int32_t CurrentPackageId() const noexcept;

        // Starts listeners and the sender. Returns false if the message listener could not be opened.
        bool Start(const NetConfig& config);
        // Stops listeners, closes all sockets (unblocking reads) and joins threads within `totalMs`.
        void Stop(unsigned totalMs);
        bool IsRunning() const noexcept;

        void SetMatrixNames(std::vector<std::wstring> names);

        // Queues a packet (PrepareOutgoing applied) routed by Des (ALL -> every connected matrix peer).
        void Send(mwb::Packet packet, std::optional<uint32_t> exceptId = std::nullopt);
        // Waits until the send queue drained or `ms` elapsed.
        void Flush(unsigned ms);

        // Connects to matrix machines that are not connected (one attempt per machine at a time).
        void UpdateClientSockets();
        // Closes the connection(s) to `peerId`.
        void DropPeer(uint32_t peerId);

        std::vector<PeerStatus> Peers() const;
        bool IsConnected(uint32_t peerId) const;
        std::optional<uint32_t> IdForName(std::wstring_view name) const;
        size_t ConnectedCount() const;

    private:
        struct Core;
        INetEvents& m_events;
        std::shared_ptr<mwb::PackageIdCounter> m_ids;
        std::atomic<std::shared_ptr<Core>> m_core;
    };
}
