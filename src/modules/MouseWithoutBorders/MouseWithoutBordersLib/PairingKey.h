#pragma once

// Pairing key normalization/validation (§2.1), generator (§2.2), magic number (§2.3)
// and storage codecs (§11).

#include "Common.h"
#include "Crypto.h"

namespace mwb
{
    constexpr size_t MinKeyLength = 16;
    constexpr size_t GeneratedKeyLength = 16;
    inline constexpr std::wstring_view DpapiPrefix = L"mwb-dpapi:";
    inline constexpr std::wstring_view DpapiPrefixV1 = L"mwb-dpapi:v1:";
    inline constexpr std::wstring_view KeyValidationError =
        L"Key must have at least 16 characters in length (spaces are discarded). Key must be auto generated in one of the machines.";

    // Removes all whitespace (regex \s+ -> "").
    std::wstring NormalizeKey(std::wstring_view input);
    // Normalizes, then: length >= 16 and does not start with "mwb-dpapi:" (ASCII case-insensitive).
    bool IsValidKey(std::wstring_view input);
    bool HasDpapiPrefix(std::wstring_view value) noexcept;

    // 16 chars cycling lower/upper/digit/symbol sets, one CSPRNG byte per char.
    std::wstring GenerateKey(IRandom& rng = SystemRandom::Instance());

    // Get24BitHash: 0 for empty key.
    uint32_t Get24BitHash(std::wstring_view key);

    // ---- Storage codecs (SecurityKey.value) ----------------------------------------------------
    class IKeyCodec
    {
    public:
        virtual ~IKeyCodec() = default;
        virtual std::optional<std::wstring> Protect(std::wstring_view plainKey) = 0;
        virtual std::optional<std::wstring> Unprotect(std::wstring_view stored) = 0;
    };

    // Identity codec (interactive / non-SYSTEM mode, used by Phase 5 runtime).
    class PassthroughCodec final : public IKeyCodec
    {
    public:
        std::optional<std::wstring> Protect(std::wstring_view plainKey) override { return std::wstring(plainKey); }
        std::optional<std::wstring> Unprotect(std::wstring_view stored) override { return std::wstring(stored); }
    };

    // DPAPI-NG ("LOCAL=user") codec. Format: "mwb-dpapi:v1:" + Base64(blob).
    // Uses the SID of the current process token user (or the supplied SID).
    class DpapiNgCodec final : public IKeyCodec
    {
    public:
        DpapiNgCodec();                               // current token user SID
        explicit DpapiNgCodec(Bytes userSid);         // explicit binary SID
        std::optional<std::wstring> Protect(std::wstring_view plainKey) override;
        std::optional<std::wstring> Unprotect(std::wstring_view stored) override;
        const Bytes& Sid() const noexcept { return m_sid; }

    private:
        Bytes m_sid;
    };

    Bytes GetCurrentUserSid();

    // Base64 helpers (crypt32). Decode rejects empty/malformed input.
    std::wstring Base64Encode(std::span<const uint8_t> data);
    std::optional<Bytes> Base64Decode(std::wstring_view text);

    // Startup key resolution (§11) for Passthrough mode.
    enum class StoredKeyStatus
    {
        Ok,           // key usable
        Generated,    // stored value was empty: a new key was generated (GeneratedKey = true); persist it
        ModeMismatch, // stored value is a DPAPI blob while in Passthrough mode: unusable, ask user
        Invalid,      // stored value fails validation
    };
    struct ResolvedKey
    {
        StoredKeyStatus status = StoredKeyStatus::Invalid;
        std::wstring key;         // normalized usable key (Ok/Generated)
        std::wstring storedValue; // value to persist in SecurityKey (Generated)
    };
    ResolvedKey ResolveStoredKey(std::wstring_view storedValue, IRandom& rng = SystemRandom::Instance());
}
