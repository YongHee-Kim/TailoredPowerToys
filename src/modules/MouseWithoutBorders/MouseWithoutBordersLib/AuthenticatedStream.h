#pragma once

// AuthenticatedStream (§3): "MWB\x01" hello exchange, PBKDF2-HMAC-SHA512 key derivation,
// AES-256-GCM records with key confirmation and end-of-writing markers.

#include "Crypto.h"
#include "Transport.h"

#include <atomic>
#include <memory>
#include <mutex>

namespace mwb
{
    constexpr size_t HelloSize = 38;
    constexpr size_t ChallengeSize = 32;
    constexpr size_t TranscriptSize = HelloSize * 2;
    constexpr size_t MaxRecordPayload = 16384;
    constexpr size_t RecordHeaderSize = 2;
    constexpr uint32_t Pbkdf2Iterations = 100000;

    enum class Channel : uint8_t
    {
        Message = 0,
        Clipboard = 1,
    };

    enum class AuthError
    {
        None,
        PairingSetupRequired,       // empty/whitespace key
        UnsupportedProtocolVersion, // remote hello does not start with "MWB\x01"
        ChannelOrRoleMismatch,
        KeyConfirmationFailed,      // wrong key / bad record #0
        Transport,                  // I/O failure / EOF during handshake
        Timeout,                    // handshake exceeded the timeout
        Crypto,                     // CNG failure
        AlreadyOpen,
    };

    // User-facing message for an AuthError (empty for None).
    std::wstring_view AuthErrorMessage(AuthError e) noexcept;

    using Challenge = std::array<uint8_t, ChallengeSize>;
    using Hello = std::array<uint8_t, HelloSize>;

    struct SessionKeys
    {
        std::array<uint8_t, AesKeySize> clientToServer{};
        std::array<uint8_t, AesKeySize> serverToClient{};
    };

    // Pure helpers (exposed for tests / tooling).
    Hello BuildHello(Channel channel, bool isClient, const Challenge& challenge) noexcept;
    // transcript = client hello || server hello.
    std::optional<SessionKeys> DeriveSessionKeys(std::wstring_view pairingKey, std::span<const uint8_t> transcript);
    constexpr std::array<uint8_t, GcmNonceSize> MakeNonce(uint32_t sequence) noexcept
    {
        std::array<uint8_t, GcmNonceSize> n{};
        n[8] = static_cast<uint8_t>(sequence >> 24);
        n[9] = static_cast<uint8_t>(sequence >> 16);
        n[10] = static_cast<uint8_t>(sequence >> 8);
        n[11] = static_cast<uint8_t>(sequence);
        return n;
    }

    struct AuthOptions
    {
        // Test hook: fixed challenge instead of CSPRNG bytes.
        std::optional<Challenge> challenge;
        // Whole Open() deadline; the inner stream is closed when it expires. 0 = no watchdog.
        int timeoutMs = HandshakeTimeoutMs;
    };

    class AuthenticatedStream final : public IByteStream
    {
    public:
        explicit AuthenticatedStream(std::unique_ptr<IByteStream> inner);
        ~AuthenticatedStream() override;
        AuthenticatedStream(const AuthenticatedStream&) = delete;
        AuthenticatedStream& operator=(const AuthenticatedStream&) = delete;

        // Performs the full handshake (hello, derivation, key confirmation). The pairing key is used
        // as-is (callers pass the normalized key).
        AuthError Open(std::wstring_view pairingKey, bool isClient, Channel channel, const AuthOptions& options = {});

        // IByteStream. Read returns 0 after the peer's end-of-writing record.
        ptrdiff_t Read(std::span<uint8_t> buffer) override;
        bool Write(std::span<const uint8_t> data) override;
        bool Flush() override;
        void Close() override;

        // Sends the end-of-writing marker (empty record). Further writes fail.
        bool CompleteWriting();

        bool IsOpen() const noexcept { return m_open.load(); }
        bool IsAborted() const noexcept { return m_aborted.load(); }
        bool IsClient() const noexcept { return m_isClient; }
        Channel GetChannel() const noexcept { return m_channel; }
        IByteStream& Inner() noexcept { return *m_inner; }

    private:
        AuthError DoOpen(std::wstring_view pairingKey, const AuthOptions& options);
        bool WriteRecord(std::span<const uint8_t> plaintext);
        // Reads one record into m_readBuffer. Returns false on failure (stream aborted).
        bool ReadRecord(bool& isEmpty);
        void Abort() noexcept;

        std::unique_ptr<IByteStream> m_inner;
        bool m_isClient = false;
        Channel m_channel = Channel::Message;
        std::atomic<bool> m_open{ false };
        std::atomic<bool> m_aborted{ false };

        std::mutex m_writeLock;
        AesGcm m_sendCipher;
        uint32_t m_sendSeq = 0;
        bool m_writeCompleted = false;

        std::mutex m_readLock;
        AesGcm m_recvCipher;
        uint32_t m_recvSeq = 0;
        bool m_readEof = false;
        Bytes m_readBuffer;
        size_t m_readPos = 0;
    };
}
