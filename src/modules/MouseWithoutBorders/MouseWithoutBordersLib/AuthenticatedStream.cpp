#include "AuthenticatedStream.h"

#include <condition_variable>
#include <thread>

namespace mwb
{
    namespace
    {
        constexpr uint8_t ProtocolMagic[4] = { 0x4D, 0x57, 0x42, 0x01 }; // "MWB" 0x01
    }

    std::wstring_view AuthErrorMessage(AuthError e) noexcept
    {
        switch (e)
        {
        case AuthError::None:
            return {};
        case AuthError::PairingSetupRequired:
            return L"Pairing setup is required.";
        case AuthError::UnsupportedProtocolVersion:
            return L"Update Mouse Without Borders on both computers to the same version. Keep your existing pairing key.";
        case AuthError::ChannelOrRoleMismatch:
            return L"The connection channel or role does not match.";
        case AuthError::KeyConfirmationFailed:
            return L"The security key does not match.";
        case AuthError::Timeout:
            return L"The secure connection handshake timed out.";
        case AuthError::Crypto:
            return L"A cryptographic operation failed.";
        case AuthError::AlreadyOpen:
            return L"The stream is already open.";
        case AuthError::Transport:
        default:
            return L"The connection was closed during the secure handshake.";
        }
    }

    Hello BuildHello(Channel channel, bool isClient, const Challenge& challenge) noexcept
    {
        Hello h{};
        h[0] = ProtocolMagic[0];
        h[1] = ProtocolMagic[1];
        h[2] = ProtocolMagic[2];
        h[3] = ProtocolMagic[3];
        h[4] = static_cast<uint8_t>(channel);
        h[5] = isClient ? 1 : 0;
        std::copy(challenge.begin(), challenge.end(), h.begin() + 6);
        return h;
    }

    std::optional<SessionKeys> DeriveSessionKeys(std::wstring_view pairingKey, std::span<const uint8_t> transcript)
    {
        std::string pw = WideToUtf8(pairingKey);
        std::array<uint8_t, 64> dk{};
        const bool ok = Pbkdf2Sha512(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(pw.data()), pw.size()), transcript, Pbkdf2Iterations, dk);
        SecureZero(pw.data(), pw.size());
        if (!ok)
            return std::nullopt;
        SessionKeys keys;
        std::copy(dk.begin(), dk.begin() + 32, keys.clientToServer.begin());
        std::copy(dk.begin() + 32, dk.end(), keys.serverToClient.begin());
        SecureZero(dk.data(), dk.size());
        return keys;
    }


    AuthenticatedStream::AuthenticatedStream(std::unique_ptr<IByteStream> inner) :
        m_inner(std::move(inner))
    {
    }

    AuthenticatedStream::~AuthenticatedStream()
    {
        Close();
    }

    void AuthenticatedStream::Abort() noexcept
    {
        m_aborted = true;
        m_open = false;
        if (m_inner)
            m_inner->Close();
    }

    void AuthenticatedStream::Close()
    {
        m_open = false;
        if (m_inner)
            m_inner->Close();
    }

    AuthError AuthenticatedStream::Open(std::wstring_view pairingKey, bool isClient, Channel channel, const AuthOptions& options)
    {
        if (m_open || m_aborted)
            return AuthError::AlreadyOpen;
        if (IsBlank(pairingKey))
            return AuthError::PairingSetupRequired;
        if (!m_inner)
            return AuthError::Transport;
        m_isClient = isClient;
        m_channel = channel;

        if (options.timeoutMs <= 0)
        {
            const AuthError e = DoOpen(pairingKey, options);
            if (e != AuthError::None)
                Abort();
            return e;
        }

        std::mutex mutex;
        std::condition_variable cv;
        bool done = false;
        bool timedOut = false;
        std::thread watchdog([&] {
            std::unique_lock lock(mutex);
            if (!cv.wait_for(lock, std::chrono::milliseconds(options.timeoutMs), [&] { return done; }))
            {
                timedOut = true;
                m_inner->Close();
            }
        });
        AuthError e = DoOpen(pairingKey, options);
        {
            std::lock_guard lock(mutex);
            done = true;
        }
        cv.notify_all();
        watchdog.join();
        if (timedOut)
            e = AuthError::Timeout;
        if (e != AuthError::None)
            Abort();
        else
            m_open = true;
        return e;
    }

    AuthError AuthenticatedStream::DoOpen(std::wstring_view pairingKey, const AuthOptions& options)
    {
        Challenge challenge{};
        if (options.challenge)
            challenge = *options.challenge;
        else if (!RandomBytes(challenge))
            return AuthError::Crypto;

        const Hello local = BuildHello(m_channel, m_isClient, challenge);
        if (!m_inner->Write(local) || !m_inner->Flush())
            return AuthError::Transport;

        Hello remote{};
        if (ReadExact(*m_inner, remote) != ReadStatus::Ok)
            return AuthError::Transport;
        if (!std::equal(std::begin(ProtocolMagic), std::end(ProtocolMagic), remote.begin()))
            return AuthError::UnsupportedProtocolVersion;
        const uint8_t expectedRole = m_isClient ? 0 : 1;
        if (remote[4] != static_cast<uint8_t>(m_channel) || remote[5] != expectedRole)
            return AuthError::ChannelOrRoleMismatch;

        std::array<uint8_t, TranscriptSize> transcript{};
        const Hello& clientHello = m_isClient ? local : remote;
        const Hello& serverHello = m_isClient ? remote : local;
        std::copy(clientHello.begin(), clientHello.end(), transcript.begin());
        std::copy(serverHello.begin(), serverHello.end(), transcript.begin() + HelloSize);

        auto keys = DeriveSessionKeys(pairingKey, transcript);
        if (!keys)
            return AuthError::Crypto;
        const bool keyed = m_sendCipher.SetKey(m_isClient ? keys->clientToServer : keys->serverToClient) &&
                           m_recvCipher.SetKey(m_isClient ? keys->serverToClient : keys->clientToServer);
        SecureZero(&*keys, sizeof(SessionKeys));
        if (!keyed)
            return AuthError::Crypto;

        // Key confirmation: record #0 in each direction is empty.
        {
            std::lock_guard lock(m_writeLock);
            if (!WriteRecord({}) || !m_inner->Flush())
                return AuthError::Transport;
        }
        {
            std::lock_guard lock(m_readLock);
            bool isEmpty = false;
            if (!ReadRecord(isEmpty))
                return m_aborted ? AuthError::KeyConfirmationFailed : AuthError::Transport;
            if (!isEmpty)
                return AuthError::KeyConfirmationFailed;
        }
        return AuthError::None;
    }

    bool AuthenticatedStream::WriteRecord(std::span<const uint8_t> plaintext)
    {
        if (plaintext.size() > MaxRecordPayload || m_sendSeq == 0xFFFFFFFFu)
        {
            Abort();
            return false;
        }
        Bytes record(RecordHeaderSize + plaintext.size() + GcmTagSize);
        record[0] = static_cast<uint8_t>(plaintext.size() >> 8);
        record[1] = static_cast<uint8_t>(plaintext.size());
        const auto nonce = MakeNonce(m_sendSeq);
        std::span<uint8_t> all(record);
        if (!m_sendCipher.Encrypt(nonce, all.first(RecordHeaderSize), plaintext, all.subspan(RecordHeaderSize, plaintext.size()), all.subspan(RecordHeaderSize + plaintext.size(), GcmTagSize)))
        {
            Abort();
            return false;
        }
        ++m_sendSeq;
        if (!m_inner->Write(record))
        {
            Abort();
            return false;
        }
        return true;
    }

    bool AuthenticatedStream::ReadRecord(bool& isEmpty)
    {
        if (m_recvSeq == 0xFFFFFFFFu)
        {
            Abort();
            return false;
        }
        uint8_t header[RecordHeaderSize]{};
        if (ReadExact(*m_inner, header) != ReadStatus::Ok)
        {
            Abort();
            return false;
        }
        const size_t len = (static_cast<size_t>(header[0]) << 8) | header[1];
        if (len > MaxRecordPayload)
        {
            Abort();
            return false;
        }
        Bytes body(len + GcmTagSize);
        if (ReadExact(*m_inner, body) != ReadStatus::Ok)
        {
            Abort();
            return false;
        }
        Bytes plain(len);
        const auto nonce = MakeNonce(m_recvSeq);
        std::span<const uint8_t> b(body);
        if (!m_recvCipher.Decrypt(nonce, header, b.first(len), b.subspan(len, GcmTagSize), plain))
        {
            Abort();
            return false;
        }
        ++m_recvSeq;
        isEmpty = (len == 0);
        m_readBuffer = std::move(plain);
        m_readPos = 0;
        return true;
    }

    ptrdiff_t AuthenticatedStream::Read(std::span<uint8_t> buffer)
    {
        std::lock_guard lock(m_readLock);
        if (m_aborted || !m_open)
            return m_readEof && !m_aborted ? 0 : -1;
        if (buffer.empty())
            return 0;
        while (m_readPos >= m_readBuffer.size())
        {
            if (m_readEof)
                return 0;
            bool isEmpty = false;
            if (!ReadRecord(isEmpty))
                return -1;
            if (isEmpty)
            {
                m_readEof = true;
                return 0;
            }
        }
        const size_t n = std::min(buffer.size(), m_readBuffer.size() - m_readPos);
        std::copy_n(m_readBuffer.begin() + static_cast<ptrdiff_t>(m_readPos), n, buffer.begin());
        m_readPos += n;
        return static_cast<ptrdiff_t>(n);
    }

    bool AuthenticatedStream::Write(std::span<const uint8_t> data)
    {
        std::lock_guard lock(m_writeLock);
        if (m_aborted || !m_open || m_writeCompleted)
            return false;
        size_t off = 0;
        while (off < data.size())
        {
            const size_t n = std::min(MaxRecordPayload, data.size() - off);
            if (!WriteRecord(data.subspan(off, n)))
                return false;
            off += n;
        }
        return true;
    }

    bool AuthenticatedStream::Flush()
    {
        if (m_aborted || !m_open)
            return false;
        return m_inner->Flush();
    }

    bool AuthenticatedStream::CompleteWriting()
    {
        std::lock_guard lock(m_writeLock);
        if (m_aborted || !m_open || m_writeCompleted)
            return false;
        if (!WriteRecord({}) || !m_inner->Flush())
            return false;
        m_writeCompleted = true;
        return true;
    }
}
