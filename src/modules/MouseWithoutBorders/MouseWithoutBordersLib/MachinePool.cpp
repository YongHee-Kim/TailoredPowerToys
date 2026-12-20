#include "MachinePool.h"

namespace mwb
{
    uint32_t GenerateMachineId(IRandom& rng)
    {
        for (int attempt = 0; attempt < 64; ++attempt)
        {
            uint8_t b[4]{};
            if (!rng.Fill(b))
                break;
            const uint32_t v = ReadU32Le(b) & 0x7FFFFFFFu;
            if (v != 0 && v != 255)
                return v;
        }
        return 1;
    }

    MachinePool MachinePool::Parse(std::wstring_view s)
    {
        MachinePool pool;
        size_t slot = 0;
        size_t pos = 0;
        while (slot < MAX_MACHINE && pos <= s.size())
        {
            size_t end = s.find(L',', pos);
            if (end == std::wstring_view::npos)
                end = s.size();
            const std::wstring_view entry = s.substr(pos, end - pos);
            const size_t colon = entry.rfind(L':');
            std::wstring_view name = colon == std::wstring_view::npos ? entry : entry.substr(0, colon);
            std::wstring_view idText = colon == std::wstring_view::npos ? std::wstring_view{} : Trim(entry.substr(colon + 1));
            uint64_t id = 0;
            bool ok = !idText.empty();
            for (wchar_t c : idText)
            {
                if (c < L'0' || c > L'9' || id > 0xFFFFFFFFull)
                {
                    ok = false;
                    break;
                }
                id = id * 10 + static_cast<uint64_t>(c - L'0');
            }
            if (!ok || id > 0xFFFFFFFFull)
                id = 0;
            pool.m_slots[slot].name = std::wstring(Trim(name));
            pool.m_slots[slot].id = static_cast<uint32_t>(id);
            ++slot;
            pos = end + 1;
        }
        return pool;
    }

    std::wstring MachinePool::Serialize() const
    {
        std::wstring s;
        for (size_t i = 0; i < MAX_MACHINE; ++i)
        {
            if (i)
                s += L',';
            const auto& m = m_slots[i];
            s += m.name;
            s += L':';
            if (!m.name.empty())
                s += std::to_wstring(m.id);
        }
        return s;
    }

    const MachineInfo* MachinePool::Find(std::wstring_view name) const
    {
        const std::wstring_view n = Trim(name);
        if (n.empty())
            return nullptr;
        for (const auto& m : m_slots)
            if (!m.name.empty() && EqualsIgnoreCase(m.name, n))
                return &m;
        return nullptr;
    }

    std::optional<uint32_t> MachinePool::ResolveId(std::wstring_view name) const
    {
        if (const auto* m = Find(name))
            return m->id;
        return std::nullopt;
    }

    std::optional<std::wstring> MachinePool::ResolveName(uint32_t id) const
    {
        for (const auto& m : m_slots)
            if (!m.name.empty() && m.id == id)
                return m.name;
        return std::nullopt;
    }

    MachinePool::LearnResult MachinePool::Learn(std::wstring_view name, uint32_t id, uint64_t nowMs)
    {
        const std::wstring_view n = Trim(name);
        if (n.empty())
            return LearnResult::Rejected;
        for (auto& m : m_slots)
        {
            if (!m.name.empty() && EqualsIgnoreCase(m.name, n))
            {
                m.id = id;
                m.lastHeardMs = nowMs;
                return LearnResult::Updated;
            }
        }
        for (auto& m : m_slots)
        {
            if (m.name.empty())
            {
                m.name = std::wstring(n);
                m.id = id;
                m.lastHeardMs = nowMs;
                return LearnResult::Added;
            }
        }
        return LearnResult::Rejected;
    }

    bool MachinePool::Remove(uint32_t id)
    {
        for (auto& m : m_slots)
        {
            if (!m.name.empty() && m.id == id)
            {
                m = MachineInfo{};
                return true;
            }
        }
        return false;
    }

    size_t MachinePool::RemoveDead(uint64_t nowMs, std::wstring_view keepName)
    {
        size_t removed = 0;
        for (auto& m : m_slots)
        {
            if (m.name.empty() || (!keepName.empty() && EqualsIgnoreCase(m.name, Trim(keepName))))
                continue;
            if (nowMs > m.lastHeardMs && nowMs - m.lastHeardMs > HEARTBEAT_TIMEOUT_MS)
            {
                m = MachineInfo{};
                ++removed;
            }
        }
        return removed;
    }
}
