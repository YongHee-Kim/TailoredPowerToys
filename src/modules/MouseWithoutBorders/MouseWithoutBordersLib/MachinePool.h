#pragma once

// Machine pool (§10) and machine ID generation.

#include "Common.h"
#include "Crypto.h"

namespace mwb
{
    constexpr size_t MAX_MACHINE = 4;
    constexpr uint64_t HEARTBEAT_TIMEOUT_MS = 1500000;
    inline constexpr std::wstring_view DefaultMachinePool = L":,:,:,:";

    // Random machine ID in [1, INT32_MAX] excluding 255.
    uint32_t GenerateMachineId(IRandom& rng = SystemRandom::Instance());

    struct MachineInfo
    {
        std::wstring name;
        uint32_t id = 0;
        uint64_t lastHeardMs = 0; // runtime-only, not serialized

        bool Empty() const noexcept { return name.empty(); }
    };

    class MachinePool
    {
    public:
        enum class LearnResult
        {
            Added,
            Updated,
            Rejected, // the 5th machine
        };

        MachinePool() = default;

        // Lenient parse of "name:id,name:id,..." (missing/invalid id -> 0). Extra entries are ignored.
        static MachinePool Parse(std::wstring_view s);
        // Always 4 comma-separated "name:id" entries; empty slot -> ":".
        std::wstring Serialize() const;

        // Case-insensitive, trimmed name lookup.
        std::optional<uint32_t> ResolveId(std::wstring_view name) const;
        std::optional<std::wstring> ResolveName(uint32_t id) const;
        const MachineInfo* Find(std::wstring_view name) const;

        // Learn/update a machine: existing name -> update id/time; else first empty slot; else Rejected.
        LearnResult Learn(std::wstring_view name, uint32_t id, uint64_t nowMs = 0);
        // Clears the slot whose id matches. Returns true if removed.
        bool Remove(uint32_t id);
        // Clears entries (except `keepName`) not heard for HEARTBEAT_TIMEOUT_MS. Returns removed count.
        size_t RemoveDead(uint64_t nowMs, std::wstring_view keepName = {});

        const std::array<MachineInfo, MAX_MACHINE>& Slots() const noexcept { return m_slots; }
        std::array<MachineInfo, MAX_MACHINE>& Slots() noexcept { return m_slots; }

    private:
        std::array<MachineInfo, MAX_MACHINE> m_slots;
    };
}
