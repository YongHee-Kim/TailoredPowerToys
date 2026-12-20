#include "PairingKey.h"

#include <Windows.h>
#include <ncrypt.h>
#include <ncryptprotect.h>
#include <wincrypt.h>

#include <cwctype>

#pragma comment(lib, "ncrypt.lib")
#pragma comment(lib, "crypt32.lib")
#pragma comment(lib, "advapi32.lib")

namespace mwb
{
    std::wstring NormalizeKey(std::wstring_view input)
    {
        std::wstring out;
        out.reserve(input.size());
        for (wchar_t c : input)
        {
            if (std::iswspace(c) == 0)
                out.push_back(c);
        }
        return out;
    }

    bool HasDpapiPrefix(std::wstring_view value) noexcept
    {
        return StartsWithIgnoreCaseAscii(value, DpapiPrefix);
    }

    bool IsValidKey(std::wstring_view input)
    {
        const std::wstring k = NormalizeKey(input);
        return k.size() >= MinKeyLength && !HasDpapiPrefix(k);
    }

    std::wstring GenerateKey(IRandom& rng)
    {
        static constexpr std::wstring_view sets[] = {
            L"abcdefghjkmnpqrstuvxyz",
            L"ABCDEFGHJKMNPQRSTUVXYZ",
            L"123456789",
            L"~!@#$%^*()_-+=:;<,>.?/\\|[]",
        };
        std::wstring key;
        while (key.size() < GeneratedKeyLength)
        {
            for (const std::wstring_view set : sets)
            {
                uint8_t b = 0;
                if (!rng.Fill(std::span<uint8_t>(&b, 1)))
                    return {};
                key.push_back(set[b % set.size()]);
                if (key.size() >= GeneratedKeyLength)
                    break;
            }
        }
        return key;
    }

    uint32_t Get24BitHash(std::wstring_view key)
    {
        if (key.empty())
            return 0;
        std::array<uint8_t, 32> buf{};
        for (size_t i = 0; i < buf.size() && i < key.size(); ++i)
            buf[i] = static_cast<uint8_t>(key[i] & 0xFF);
        auto h = Sha512(buf);
        for (int i = 0; i < 50000; ++i)
            h = Sha512(h);
        SecureZero(buf.data(), buf.size());
        const uint32_t magic = (static_cast<uint32_t>(h[0]) << 23) + (static_cast<uint32_t>(h[1]) << 16) + (static_cast<uint32_t>(h[63]) << 8) + static_cast<uint32_t>(h[2]);
        return magic;
    }

    // ---- Base64 -----------------------------------------------------------------------------
    std::wstring Base64Encode(std::span<const uint8_t> data)
    {
        if (data.empty())
            return {};
        DWORD n = 0;
        const DWORD flags = CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF;
        if (!CryptBinaryToStringW(data.data(), static_cast<DWORD>(data.size()), flags, nullptr, &n) || n == 0)
            return {};
        std::wstring out(n, L'\0');
        if (!CryptBinaryToStringW(data.data(), static_cast<DWORD>(data.size()), flags, out.data(), &n))
            return {};
        out.resize(n);
        while (!out.empty() && out.back() == L'\0')
            out.pop_back();
        return out;
    }

    std::optional<Bytes> Base64Decode(std::wstring_view text)
    {
        if (text.empty())
            return std::nullopt;
        // Strict alphabet check (CryptStringToBinary is lenient about some characters).
        size_t pad = 0;
        for (size_t i = 0; i < text.size(); ++i)
        {
            const wchar_t c = text[i];
            const bool alpha = (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'+' || c == L'/';
            if (c == L'=')
            {
                ++pad;
                continue;
            }
            if (!alpha || pad > 0)
                return std::nullopt;
        }
        if (pad > 2 || (text.size() % 4) != 0)
            return std::nullopt;
        DWORD n = 0;
        if (!CryptStringToBinaryW(text.data(), static_cast<DWORD>(text.size()), CRYPT_STRING_BASE64, nullptr, &n, nullptr, nullptr) || n == 0)
            return std::nullopt;
        Bytes out(n);
        if (!CryptStringToBinaryW(text.data(), static_cast<DWORD>(text.size()), CRYPT_STRING_BASE64, out.data(), &n, nullptr, nullptr))
            return std::nullopt;
        out.resize(n);
        return out;
    }

    // ---- SID --------------------------------------------------------------------------------
    Bytes GetCurrentUserSid()
    {
        HANDLE token = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
            return {};
        DWORD size = 0;
        GetTokenInformation(token, TokenUser, nullptr, 0, &size);
        Bytes buffer(size);
        Bytes result;
        if (size && GetTokenInformation(token, TokenUser, buffer.data(), size, &size))
        {
            const auto* tu = reinterpret_cast<const TOKEN_USER*>(buffer.data());
            const DWORD len = GetLengthSid(tu->User.Sid);
            const auto* p = static_cast<const uint8_t*>(tu->User.Sid);
            result.assign(p, p + len);
        }
        CloseHandle(token);
        return result;
    }

    // ---- DPAPI-NG ---------------------------------------------------------------------------
    DpapiNgCodec::DpapiNgCodec() :
        m_sid(GetCurrentUserSid())
    {
    }

    DpapiNgCodec::DpapiNgCodec(Bytes userSid) :
        m_sid(std::move(userSid))
    {
    }

    std::optional<std::wstring> DpapiNgCodec::Protect(std::wstring_view plainKey)
    {
        if (m_sid.empty() || m_sid.size() > 255 || IsBlank(plainKey))
            return std::nullopt;
        const std::string utf8 = WideToUtf8(plainKey);
        Bytes plain;
        plain.reserve(1 + m_sid.size() + utf8.size());
        plain.push_back(static_cast<uint8_t>(m_sid.size()));
        plain.insert(plain.end(), m_sid.begin(), m_sid.end());
        plain.insert(plain.end(), utf8.begin(), utf8.end());

        NCRYPT_DESCRIPTOR_HANDLE desc = nullptr;
        std::optional<std::wstring> result;
        if (NCryptCreateProtectionDescriptor(L"LOCAL=user", 0, &desc) == ERROR_SUCCESS)
        {
            BYTE* blob = nullptr;
            ULONG blobLen = 0;
            if (NCryptProtectSecret(desc, NCRYPT_SILENT_FLAG, plain.data(), static_cast<ULONG>(plain.size()), nullptr, nullptr, &blob, &blobLen) == ERROR_SUCCESS && blob)
            {
                result = std::wstring(DpapiPrefixV1) + Base64Encode(std::span<const uint8_t>(blob, blobLen));
                LocalFree(blob);
            }
            NCryptCloseProtectionDescriptor(desc);
        }
        SecureZero(plain.data(), plain.size());
        return result;
    }

    std::optional<std::wstring> DpapiNgCodec::Unprotect(std::wstring_view stored)
    {
        if (m_sid.empty() || stored.size() < DpapiPrefixV1.size() || stored.substr(0, DpapiPrefixV1.size()) != DpapiPrefixV1)
            return std::nullopt;
        auto blob = Base64Decode(stored.substr(DpapiPrefixV1.size()));
        if (!blob || blob->empty())
            return std::nullopt;

        // 1. Validate the descriptor without decrypting.
        {
            NCRYPT_DESCRIPTOR_HANDLE desc = nullptr;
            BYTE* data = nullptr;
            ULONG dataLen = 0;
            if (NCryptUnprotectSecret(&desc, NCRYPT_UNPROTECT_NO_DECRYPT, blob->data(), static_cast<ULONG>(blob->size()), nullptr, nullptr, &data, &dataLen) != ERROR_SUCCESS || !desc)
            {
                if (data)
                    LocalFree(data);
                if (desc)
                    NCryptCloseProtectionDescriptor(desc);
                return std::nullopt;
            }
            if (data)
                LocalFree(data);
            void* info = nullptr;
            bool ok = false;
            if (NCryptGetProtectionDescriptorInfo(desc, nullptr, NCRYPT_PROTECTION_INFO_TYPE_DESCRIPTOR_STRING, &info) == ERROR_SUCCESS && info)
            {
                ok = std::wstring_view(static_cast<const wchar_t*>(info)) == L"LOCAL=user";
                LocalFree(info);
            }
            NCryptCloseProtectionDescriptor(desc);
            if (!ok)
                return std::nullopt;
        }

        // 2. Decrypt.
        NCRYPT_DESCRIPTOR_HANDLE desc = nullptr;
        BYTE* data = nullptr;
        ULONG dataLen = 0;
        if (NCryptUnprotectSecret(&desc, NCRYPT_SILENT_FLAG, blob->data(), static_cast<ULONG>(blob->size()), nullptr, nullptr, &data, &dataLen) != ERROR_SUCCESS || !data)
        {
            if (desc)
                NCryptCloseProtectionDescriptor(desc);
            return std::nullopt;
        }
        if (desc)
            NCryptCloseProtectionDescriptor(desc);

        std::optional<std::wstring> result;
        const size_t sidLen = m_sid.size();
        if (dataLen > 1 + sidLen && data[0] == sidLen && ConstantTimeEquals(std::span<const uint8_t>(data + 1, sidLen), m_sid))
        {
            auto key = Utf8ToWide(std::string_view(reinterpret_cast<const char*>(data + 1 + sidLen), dataLen - 1 - sidLen));
            if (key && !IsBlank(*key) && !HasDpapiPrefix(*key))
                result = std::move(*key);
        }
        SecureZero(data, dataLen);
        LocalFree(data);
        return result;
    }

    ResolvedKey ResolveStoredKey(std::wstring_view storedValue, IRandom& rng)
    {
        ResolvedKey r;
        if (storedValue.empty())
        {
            r.key = GenerateKey(rng);
            r.storedValue = r.key;
            r.status = r.key.empty() ? StoredKeyStatus::Invalid : StoredKeyStatus::Generated;
            return r;
        }
        if (HasDpapiPrefix(Trim(storedValue)))
        {
            r.status = StoredKeyStatus::ModeMismatch;
            return r;
        }
        if (!IsValidKey(storedValue))
        {
            r.status = StoredKeyStatus::Invalid;
            return r;
        }
        r.key = NormalizeKey(storedValue);
        r.status = StoredKeyStatus::Ok;
        return r;
    }
}
