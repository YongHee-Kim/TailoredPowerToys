#include "pch.h"

#include "ConnectionManager.h"

#include "Constants.h"
#include "RuntimeLogic.h"
#include "WorkerSet.h"

#include <common/logger/logger.h>

namespace mwbrt
{
    namespace
    {
        struct Conn
        {
            std::unique_ptr<mwb::AuthenticatedStream> stream;
            mwb::SocketHandle socket = mwb::InvalidSocketHandle;
            bool isClient = false;
            std::wstring expectedName; // outbound target name
            std::wstring remote;       // remote address text
            std::atomic<uint32_t> peerId{ 0 };
            std::wstring peerName; // written once before `identified`
            std::atomic<bool> identified{ false };
            std::atomic<bool> alive{ true };
            std::mutex writeLock;

            void Close() noexcept
            {
                alive.store(false);
                if (stream)
                {
                    stream->Close();
                }
            }
        };

        struct QueueItem
        {
            mwb::Packet packet;
            std::optional<uint32_t> exceptId;
        };

        bool ContainsName(const std::vector<std::wstring>& names, std::wstring_view name)
        {
            return std::ranges::any_of(names, [&](const std::wstring& n) { return !n.empty() && mwb::EqualsIgnoreCase(n, name); });
        }
    }

    struct ConnectionManager::Core
    {
        INetEvents* events = nullptr;
        NetConfig cfg;
        std::shared_ptr<mwb::PackageIdCounter> ids;
        std::atomic<bool> stopping{ false };

        mutable std::mutex lock;
        std::vector<std::shared_ptr<Conn>> conns;
        std::vector<std::wstring> matrixNames;
        std::vector<std::wstring> pendingConnects;

        mwb::TcpListener messageListener;
        mwb::TcpListener clipboardListener;

        std::mutex queueLock;
        std::condition_variable queueCv;
        std::deque<QueueItem> queue;
        bool sending = false;

        WorkerSet workers;

        void AcceptLoop(bool clipboard)
        {
            auto& listener = clipboard ? clipboardListener : messageListener;
            while (!stopping.load())
            {
                const mwb::SocketHandle s = listener.Accept();
                if (s == mwb::InvalidSocketHandle)
                {
                    if (stopping.load() || !listener.IsListening())
                    {
                        break;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                    continue;
                }
                if (stopping.load())
                {
                    closesocket(static_cast<SOCKET>(s));
                    break;
                }
                if (clipboard)
                {
                    events->OnClipboardSocket(s);
                }
                else
                {
                    workers.Spawn([self = Self(), s]() { self->HandleConnection(s, false, {}); });
                }
            }
        }

        std::shared_ptr<Core> Self();
        std::weak_ptr<Core> weakSelf;

        void Connect(std::wstring name)
        {
            const std::wstring target = ResolveConnectTarget(cfg.name2Ip, name);
            const uint16_t port = static_cast<uint16_t>(cfg.port + 1);
            const mwb::SocketHandle s = mwb::ConnectTcp(target, port, mwb::ConnectTimeoutMs);
            if (s == mwb::InvalidSocketHandle || stopping.load())
            {
                if (s != mwb::InvalidSocketHandle)
                {
                    closesocket(static_cast<SOCKET>(s));
                }
                RemovePending(name);
                return;
            }
            HandleConnection(s, true, name);
            RemovePending(name);
        }

        void RemovePending(std::wstring_view name)
        {
            std::scoped_lock l(lock);
            std::erase_if(pendingConnects, [&](const std::wstring& n) { return mwb::EqualsIgnoreCase(n, name); });
        }

        void HandleConnection(mwb::SocketHandle s, bool isClient, std::wstring expectedName)
        {
            mwb::ConfigureSocket(s, mwb::SocketKind::Message);
            auto conn = std::make_shared<Conn>();
            conn->socket = s;
            conn->isClient = isClient;
            conn->expectedName = std::move(expectedName);
            auto socketStream = std::make_unique<mwb::SocketStream>(s);
            conn->remote = socketStream->RemoteAddress();
            conn->stream = std::make_unique<mwb::AuthenticatedStream>(std::move(socketStream));
            {
                std::scoped_lock l(lock);
                if (stopping.load())
                {
                    conn->Close();
                    return;
                }
                conns.push_back(conn);
            }

            RunConnection(*conn);

            conn->Close();
            const uint32_t peer = conn->peerId.load();
            const bool wasIdentified = conn->identified.load();
            bool otherAlive = false;
            {
                std::scoped_lock l(lock);
                std::erase(conns, conn);
                otherAlive = std::ranges::any_of(conns, [&](const auto& c) { return c->identified.load() && c->alive.load() && c->peerId.load() == peer; });
            }
            if (wasIdentified && !otherAlive && !stopping.load())
            {
                Logger::info(L"MWB: connection to {} ({}) closed", conn->peerName, peer);
                events->OnPeerDisconnected(peer);
            }
        }

        void RunConnection(Conn& conn)
        {
            const std::wstring& remote = conn.remote;
            const mwb::AuthError err = conn.stream->Open(cfg.key, conn.isClient, mwb::Channel::Message);
            if (err != mwb::AuthError::None)
            {
                if (!stopping.load())
                {
                    Logger::warn(L"MWB: handshake with {} failed: {}", conn.expectedName.empty() ? remote : conn.expectedName, mwb::AuthErrorMessage(err));
                    events->OnAuthFailure(err, conn.expectedName.empty() ? remote : conn.expectedName);
                }
                return;
            }

            // Identification (§6).
            if (!mwb::IsValidMachineId(cfg.localId))
            {
                return;
            }
            {
                std::scoped_lock wl(conn.writeLock);
                if (!mwb::WriteMessageFrame(*conn.stream, mwb::MakeHandshakePacket(cfg.localId, cfg.localName), cfg.magic))
                {
                    return;
                }
            }
            mwb::Packet hs;
            if (mwb::ReadMessageFrame(*conn.stream, cfg.magic, hs) != mwb::FrameStatus::Ok || !mwb::ValidateIdentification(hs))
            {
                Logger::warn(L"MWB: identification with {} failed", remote);
                return;
            }
            const uint32_t peerId = hs.Src();
            if (peerId == cfg.localId)
            {
                Logger::warn(L"MWB: peer {} uses our machine ID; dropping", hs.MachineName());
                return;
            }
            conn.peerName = hs.MachineName();
            conn.peerId.store(peerId);

            // Resolve duplicate connections deterministically: prefer the one whose client has the
            // smaller machine ID (both sides compute the same answer).
            const auto preferred = [&](const Conn& c) {
                const uint32_t clientId = c.isClient ? cfg.localId : c.peerId.load();
                const uint32_t serverId = c.isClient ? c.peerId.load() : cfg.localId;
                return clientId < serverId;
            };
            std::vector<std::shared_ptr<Conn>> toClose;
            {
                std::scoped_lock l(lock);
                for (const auto& other : conns)
                {
                    if (other.get() == &conn || !other->identified.load() || !other->alive.load() || other->peerId.load() != peerId)
                    {
                        continue;
                    }
                    if (preferred(*other) && !preferred(conn))
                    {
                        Logger::info(L"MWB: duplicate connection to {}; keeping existing", conn.peerName);
                        return;
                    }
                    toClose.push_back(other);
                }
                conn.identified.store(true);
            }
            for (const auto& c : toClose)
            {
                c->Close();
            }

            mwb::SetReceiveTimeout(conn.socket, 0);

            {
                mwb::Packet hb = mwb::MakePostIdentificationHeartbeat(cfg.generatedKey, cfg.localName);
                mwb::PrepareOutgoing(hb, *ids, cfg.localId);
                std::scoped_lock wl(conn.writeLock);
                if (!mwb::WriteMessageFrame(*conn.stream, hb, cfg.magic))
                {
                    return;
                }
            }

            Logger::info(L"MWB: connected to {} (id {}, {})", conn.peerName, peerId, conn.isClient ? L"client" : L"server");
            events->OnPeerIdentified(peerId, conn.peerName);

            mwb::DuplicateFilter filter;
            std::optional<mwb::SmallClipboardAssembler> assembler;
            std::optional<mwb::ShortcutsAssembler> shortcutsAssembler;
            while (!stopping.load() && conn.alive.load())
            {
                mwb::Packet p;
                const mwb::FrameStatus st = mwb::ReadMessageFrame(*conn.stream, cfg.magic, p);
                if (st != mwb::FrameStatus::Ok)
                {
                    break;
                }
                if (mwb::IsProtocolErrorAfterIdentification(p.TypeValue()))
                {
                    Logger::warn(L"MWB: protocol error from {} (type {})", conn.peerName, p.TypeValue());
                    break;
                }
                if (!filter.ShouldProcess(p))
                {
                    continue;
                }
                if (assembler)
                {
                    switch (assembler->Feed(p))
                    {
                    case mwb::SmallClipboardAssembler::Result::Appended:
                        continue;
                    case mwb::SmallClipboardAssembler::Result::Done:
                        events->OnSmallClipboard(assembler->Type(), assembler->Data(), peerId);
                        assembler.reset();
                        continue;
                    case mwb::SmallClipboardAssembler::Result::Aborted:
                        Logger::warn(L"MWB: small clipboard from {} aborted", conn.peerName);
                        assembler.reset();
                        continue;
                    case mwb::SmallClipboardAssembler::Result::DispatchOther:
                    default:
                        break;
                    }
                }
                else if (p.Type() == mwb::PackageType::ClipboardText || p.Type() == mwb::PackageType::ClipboardImage)
                {
                    assembler.emplace(p);
                    continue;
                }
                else if (p.Type() == mwb::PackageType::ClipboardDataEnd)
                {
                    continue;
                }

                if (shortcutsAssembler)
                {
                    switch (shortcutsAssembler->Feed(p))
                    {
                    case mwb::ShortcutsAssembler::Result::Appended:
                        continue;
                    case mwb::ShortcutsAssembler::Result::Done:
                        events->OnShortcutsData(shortcutsAssembler->Data(), peerId);
                        shortcutsAssembler.reset();
                        continue;
                    case mwb::ShortcutsAssembler::Result::Aborted:
                        Logger::warn(L"MWB: shortcut sync payload from {} aborted", conn.peerName);
                        shortcutsAssembler.reset();
                        continue;
                    case mwb::ShortcutsAssembler::Result::DispatchOther:
                    default:
                        break;
                    }
                }
                else if (p.Type() == mwb::PackageType::ShortcutsData)
                {
                    shortcutsAssembler.emplace(p);
                    continue;
                }
                else if (p.Type() == mwb::PackageType::ShortcutsDataEnd)
                {
                    continue;
                }

                events->OnPacket(p, peerId);
            }
        }

        void SenderLoop()
        {
            for (;;)
            {
                QueueItem item;
                {
                    std::unique_lock l(queueLock);
                    sending = false;
                    queueCv.notify_all();
                    queueCv.wait(l, [&] { return stopping.load() || !queue.empty(); });
                    if (queue.empty())
                    {
                        return; // stopping
                    }
                    item = queue.front();
                    queue.pop_front();
                    sending = true;
                }

                std::vector<std::shared_ptr<Conn>> targets;
                {
                    std::scoped_lock l(lock);
                    for (const auto& c : conns)
                    {
                        if (!c->identified.load() || !c->alive.load())
                        {
                            continue;
                        }
                        const bool inMatrix = ContainsName(matrixNames, c->peerName);
                        if (mwb::ShouldRouteTo(item.packet.Des(), c->peerId.load(), inMatrix, item.exceptId))
                        {
                            targets.push_back(c);
                        }
                    }
                }
                for (const auto& c : targets)
                {
                    bool ok = false;
                    {
                        std::scoped_lock wl(c->writeLock);
                        ok = mwb::WriteMessageFrame(*c->stream, item.packet, cfg.magic);
                    }
                    if (!ok)
                    {
                        Logger::warn(L"MWB: send to {} failed; closing", c->peerName);
                        c->Close();
                    }
                }
            }
        }
    };

    std::shared_ptr<ConnectionManager::Core> ConnectionManager::Core::Self()
    {
        return weakSelf.lock();
    }

    ConnectionManager::ConnectionManager(INetEvents& events) :
        m_events(events), m_ids(std::make_shared<mwb::PackageIdCounter>(0))
    {
    }

    ConnectionManager::~ConnectionManager()
    {
        Stop(kThreadJoinMs);
    }

    void ConnectionManager::SeedPackageId(int32_t seed) noexcept
    {
        // Counter only moves forward.
        while (m_ids->Current() < seed)
        {
            m_ids->Next();
        }
    }

    int32_t ConnectionManager::CurrentPackageId() const noexcept
    {
        return m_ids->Current();
    }

    bool ConnectionManager::Start(const NetConfig& config)
    {
        Stop(kThreadJoinMs);

        auto core = std::make_shared<Core>();
        core->weakSelf = core;
        core->events = &m_events;
        core->cfg = config;
        core->ids = m_ids;

        if (!core->messageListener.Listen(static_cast<uint16_t>(config.port + 1)))
        {
            Logger::error("MWB: cannot listen on message port {}: {}", config.port + 1, WSAGetLastError());
            return false;
        }
        if (!core->clipboardListener.Listen(config.port))
        {
            Logger::warn("MWB: cannot listen on clipboard port {}: {}", config.port, WSAGetLastError());
        }

        core->workers.Spawn([core]() { core->SenderLoop(); });
        core->workers.Spawn([core]() { core->AcceptLoop(false); });
        if (core->clipboardListener.IsListening())
        {
            core->workers.Spawn([core]() { core->AcceptLoop(true); });
        }
        m_core.store(core);
        Logger::info("MWB: network started (ports {}/{})", config.port, config.port + 1);
        return true;
    }

    void ConnectionManager::Stop(unsigned totalMs)
    {
        auto core = m_core.exchange(nullptr);
        if (!core)
        {
            return;
        }
        core->stopping.store(true);
        core->messageListener.Close();
        core->clipboardListener.Close();
        {
            std::scoped_lock l(core->lock);
            for (const auto& c : core->conns)
            {
                c->Close();
            }
        }
        {
            std::scoped_lock l(core->queueLock);
            core->queueCv.notify_all();
        }
        core->workers.JoinAll(totalMs);
        Logger::info("MWB: network stopped");
    }

    bool ConnectionManager::IsRunning() const noexcept
    {
        return m_core.load() != nullptr;
    }

    void ConnectionManager::SetMatrixNames(std::vector<std::wstring> names)
    {
        if (auto core = m_core.load())
        {
            std::scoped_lock l(core->lock);
            core->matrixNames = std::move(names);
        }
    }

    void ConnectionManager::Send(mwb::Packet packet, std::optional<uint32_t> exceptId)
    {
        auto core = m_core.load();
        if (!core || core->stopping.load())
        {
            return;
        }
        mwb::PrepareOutgoing(packet, *m_ids, core->cfg.localId);
        {
            std::scoped_lock l(core->queueLock);
            // Back-pressure guard: never let the queue grow without bound (e.g. a stuck peer).
            if (core->queue.size() > 200000)
            {
                return;
            }
            core->queue.push_back(QueueItem{ packet, exceptId });
        }
        core->queueCv.notify_all();
    }

    void ConnectionManager::Flush(unsigned ms)
    {
        auto core = m_core.load();
        if (!core)
        {
            return;
        }
        std::unique_lock l(core->queueLock);
        core->queueCv.wait_for(l, std::chrono::milliseconds(ms), [&] { return core->stopping.load() || (core->queue.empty() && !core->sending); });
    }

    void ConnectionManager::UpdateClientSockets()
    {
        auto core = m_core.load();
        if (!core || core->stopping.load())
        {
            return;
        }
        core->workers.Reap();
        std::vector<std::wstring> toConnect;
        {
            std::scoped_lock l(core->lock);
            for (const auto& name : core->matrixNames)
            {
                if (name.empty() || mwb::EqualsIgnoreCase(name, core->cfg.localName))
                {
                    continue;
                }
                const bool connected = std::ranges::any_of(core->conns, [&](const auto& c) {
                    return c->alive.load() && ((c->identified.load() && mwb::EqualsIgnoreCase(c->peerName, name)) ||
                                               (!c->identified.load() && mwb::EqualsIgnoreCase(c->expectedName, name)));
                });
                if (connected || ContainsName(core->pendingConnects, name))
                {
                    continue;
                }
                core->pendingConnects.push_back(name);
                toConnect.push_back(name);
            }
        }
        for (auto& name : toConnect)
        {
            core->workers.Spawn([core, name]() { core->Connect(name); });
        }
    }

    void ConnectionManager::DropPeer(uint32_t peerId)
    {
        auto core = m_core.load();
        if (!core)
        {
            return;
        }
        std::scoped_lock l(core->lock);
        for (const auto& c : core->conns)
        {
            if (c->peerId.load() == peerId)
            {
                c->Close();
            }
        }
    }

    std::vector<PeerStatus> ConnectionManager::Peers() const
    {
        std::vector<PeerStatus> out;
        auto core = m_core.load();
        if (!core)
        {
            return out;
        }
        std::scoped_lock l(core->lock);
        for (const auto& c : core->conns)
        {
            if (c->identified.load() && c->alive.load())
            {
                out.push_back(PeerStatus{ c->peerId.load(), c->peerName, c->isClient });
            }
        }
        return out;
    }

    bool ConnectionManager::IsConnected(uint32_t peerId) const
    {
        return std::ranges::any_of(Peers(), [&](const PeerStatus& p) { return p.id == peerId; });
    }

    std::optional<uint32_t> ConnectionManager::IdForName(std::wstring_view name) const
    {
        for (const auto& p : Peers())
        {
            if (mwb::EqualsIgnoreCase(p.name, name))
            {
                return p.id;
            }
        }
        return std::nullopt;
    }

    size_t ConnectionManager::ConnectedCount() const
    {
        std::vector<uint32_t> ids;
        for (const auto& p : Peers())
        {
            if (std::ranges::find(ids, p.id) == ids.end())
            {
                ids.push_back(p.id);
            }
        }
        return ids.size();
    }
}
