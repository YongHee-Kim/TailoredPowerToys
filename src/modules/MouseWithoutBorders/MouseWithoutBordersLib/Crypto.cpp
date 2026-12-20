#include "Crypto.h"

#include <Windows.h>
#include <bcrypt.h>

#pragma comment(lib, "bcrypt.lib")

namespace mwb
{
    namespace
    {
        constexpr bool Ok(NTSTATUS s) noexcept { return s >= 0; }

        // CNG input buffers are declared non-const but are never written.
        PUCHAR Mutable(const uint8_t* p) noexcept
        {
#pragma warning(suppress : 26492)
            return const_cast<PUCHAR>(p);
        }

        BCRYPT_ALG_HANDLE HmacSha512Provider() noexcept
        {
            static BCRYPT_ALG_HANDLE handle = []() noexcept {
                BCRYPT_ALG_HANDLE h = nullptr;
                if (!Ok(BCryptOpenAlgorithmProvider(&h, BCRYPT_SHA512_ALGORITHM, nullptr, BCRYPT_ALG_HANDLE_HMAC_FLAG)))
                    return static_cast<BCRYPT_ALG_HANDLE>(nullptr);
                return h;
            }();
            return handle;
        }
    }

    bool SystemRandom::Fill(std::span<uint8_t> out) noexcept
    {
        if (out.empty())
            return true;
        return Ok(BCryptGenRandom(nullptr, out.data(), static_cast<ULONG>(out.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG));
    }

    SystemRandom& SystemRandom::Instance() noexcept
    {
        static SystemRandom instance;
        return instance;
    }

    bool RandomBytes(std::span<uint8_t> out) noexcept
    {
        return SystemRandom::Instance().Fill(out);
    }

    std::array<uint8_t, Sha512Size> Sha512(std::span<const uint8_t> data) noexcept
    {
        std::array<uint8_t, Sha512Size> out{};
        BCryptHash(BCRYPT_SHA512_ALG_HANDLE, nullptr, 0, Mutable(data.data()), static_cast<ULONG>(data.size()), out.data(), static_cast<ULONG>(out.size()));
        return out;
    }

    bool Pbkdf2Sha512(std::span<const uint8_t> password, std::span<const uint8_t> salt, uint64_t iterations, std::span<uint8_t> out) noexcept
    {
        BCRYPT_ALG_HANDLE h = HmacSha512Provider();
        if (!h || out.empty())
            return false;
        // BCryptDeriveKeyPBKDF2 rejects null pointers for zero-length inputs on some versions; use a dummy byte.
        static UCHAR dummy = 0;
        PUCHAR pw = password.empty() ? &dummy : Mutable(password.data());
        PUCHAR sl = salt.empty() ? &dummy : Mutable(salt.data());
        return Ok(BCryptDeriveKeyPBKDF2(h, pw, static_cast<ULONG>(password.size()), sl, static_cast<ULONG>(salt.size()), iterations, out.data(), static_cast<ULONG>(out.size()), 0));
    }

    AesGcm::~AesGcm()
    {
        Reset();
    }

    void AesGcm::Reset() noexcept
    {
        if (m_key)
        {
            BCryptDestroyKey(static_cast<BCRYPT_KEY_HANDLE>(m_key));
            m_key = nullptr;
        }
    }

    bool AesGcm::SetKey(std::span<const uint8_t> key32) noexcept
    {
        Reset();
        if (key32.size() != AesKeySize)
            return false;
        BCRYPT_KEY_HANDLE key = nullptr;
        if (!Ok(BCryptGenerateSymmetricKey(BCRYPT_AES_GCM_ALG_HANDLE, &key, nullptr, 0, Mutable(key32.data()), static_cast<ULONG>(key32.size()), 0)))
            return false;
        m_key = key;
        return true;
    }

    bool AesGcm::Encrypt(std::span<const uint8_t> nonce, std::span<const uint8_t> aad, std::span<const uint8_t> plaintext, std::span<uint8_t> ciphertext, std::span<uint8_t> tag) noexcept
    {
        if (!m_key || nonce.size() != GcmNonceSize || tag.size() != GcmTagSize || ciphertext.size() != plaintext.size())
            return false;
        BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
        BCRYPT_INIT_AUTH_MODE_INFO(info);
        info.pbNonce = Mutable(nonce.data());
        info.cbNonce = static_cast<ULONG>(nonce.size());
        info.pbAuthData = aad.empty() ? nullptr : Mutable(aad.data());
        info.cbAuthData = static_cast<ULONG>(aad.size());
        info.pbTag = tag.data();
        info.cbTag = static_cast<ULONG>(tag.size());
        ULONG written = 0;
        const NTSTATUS s = BCryptEncrypt(static_cast<BCRYPT_KEY_HANDLE>(m_key),
                                         plaintext.empty() ? nullptr : Mutable(plaintext.data()),
                                         static_cast<ULONG>(plaintext.size()),
                                         &info,
                                         nullptr,
                                         0,
                                         ciphertext.empty() ? nullptr : ciphertext.data(),
                                         static_cast<ULONG>(ciphertext.size()),
                                         &written,
                                         0);
        return Ok(s) && written == plaintext.size();
    }

    bool AesGcm::Decrypt(std::span<const uint8_t> nonce, std::span<const uint8_t> aad, std::span<const uint8_t> ciphertext, std::span<const uint8_t> tag, std::span<uint8_t> plaintext) noexcept
    {
        if (!m_key || nonce.size() != GcmNonceSize || tag.size() != GcmTagSize || ciphertext.size() != plaintext.size())
            return false;
        BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
        BCRYPT_INIT_AUTH_MODE_INFO(info);
        info.pbNonce = Mutable(nonce.data());
        info.cbNonce = static_cast<ULONG>(nonce.size());
        info.pbAuthData = aad.empty() ? nullptr : Mutable(aad.data());
        info.cbAuthData = static_cast<ULONG>(aad.size());
        info.pbTag = Mutable(tag.data());
        info.cbTag = static_cast<ULONG>(tag.size());
        ULONG written = 0;
        const NTSTATUS s = BCryptDecrypt(static_cast<BCRYPT_KEY_HANDLE>(m_key),
                                         ciphertext.empty() ? nullptr : Mutable(ciphertext.data()),
                                         static_cast<ULONG>(ciphertext.size()),
                                         &info,
                                         nullptr,
                                         0,
                                         plaintext.empty() ? nullptr : plaintext.data(),
                                         static_cast<ULONG>(plaintext.size()),
                                         &written,
                                         0);
        if (!Ok(s) || written != ciphertext.size())
        {
            SecureZero(plaintext.data(), plaintext.size());
            return false;
        }
        return true;
    }
}
