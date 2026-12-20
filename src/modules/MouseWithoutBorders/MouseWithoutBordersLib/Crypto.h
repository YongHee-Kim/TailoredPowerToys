#pragma once

// CNG (bcrypt) based crypto primitives: CSPRNG, SHA-512, PBKDF2-HMAC-SHA512, AES-256-GCM.

#include "Common.h"

namespace mwb
{
    constexpr size_t Sha512Size = 64;
    constexpr size_t AesKeySize = 32;
    constexpr size_t GcmNonceSize = 12;
    constexpr size_t GcmTagSize = 16;

    // Random source abstraction so tests can inject deterministic bytes.
    class IRandom
    {
    public:
        virtual ~IRandom() = default;
        // Fills the buffer. Returns false on failure.
        virtual bool Fill(std::span<uint8_t> out) noexcept = 0;
    };

    // BCryptGenRandom (system preferred RNG).
    class SystemRandom final : public IRandom
    {
    public:
        bool Fill(std::span<uint8_t> out) noexcept override;
        static SystemRandom& Instance() noexcept;
    };

    bool RandomBytes(std::span<uint8_t> out) noexcept;

    std::array<uint8_t, Sha512Size> Sha512(std::span<const uint8_t> data) noexcept;

    // PBKDF2-HMAC-SHA512 via BCryptDeriveKeyPBKDF2.
    bool Pbkdf2Sha512(std::span<const uint8_t> password, std::span<const uint8_t> salt, uint64_t iterations, std::span<uint8_t> out) noexcept;

    // AES-256-GCM with a 12 byte nonce and 16 byte tag.
    class AesGcm
    {
    public:
        AesGcm() = default;
        ~AesGcm();
        AesGcm(const AesGcm&) = delete;
        AesGcm& operator=(const AesGcm&) = delete;

        bool SetKey(std::span<const uint8_t> key32) noexcept;
        bool HasKey() const noexcept { return m_key != nullptr; }

        // ciphertext must have plaintext.size() bytes; tag must have 16 bytes.
        bool Encrypt(std::span<const uint8_t> nonce, std::span<const uint8_t> aad, std::span<const uint8_t> plaintext, std::span<uint8_t> ciphertext, std::span<uint8_t> tag) noexcept;
        // Returns false on authentication failure.
        bool Decrypt(std::span<const uint8_t> nonce, std::span<const uint8_t> aad, std::span<const uint8_t> ciphertext, std::span<const uint8_t> tag, std::span<uint8_t> plaintext) noexcept;

    private:
        void Reset() noexcept;
        void* m_key = nullptr; // BCRYPT_KEY_HANDLE
    };
}
