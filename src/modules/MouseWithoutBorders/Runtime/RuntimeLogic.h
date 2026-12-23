#pragma once

// Pure (Win32-state free) runtime logic: hotkey matching, key state tracking, edge detection,
// universal coordinate mapping, matrix construction from settings. Kept header-only so it can be
// unit tested without the runtime's threads/windows.

#include <MachineMatrix.h>
#include <MessageFrame.h>
#include <Settings.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mwbrt
{
    struct Rect
    {
        int32_t left = 0;
        int32_t top = 0;
        int32_t right = 0;
        int32_t bottom = 0;

        constexpr int32_t Width() const noexcept { return right - left; }
        constexpr int32_t Height() const noexcept { return bottom - top; }
        bool operator==(const Rect&) const = default;
    };

    struct Point
    {
        int32_t x = 0;
        int32_t y = 0;
    };

    // ---- Key state -------------------------------------------------------------------------------
    inline constexpr uint8_t VK_SHIFT_ = 0x10;
    inline constexpr uint8_t VK_CONTROL_ = 0x11;
    inline constexpr uint8_t VK_MENU_ = 0x12;
    inline constexpr uint8_t VK_LSHIFT_ = 0xA0;
    inline constexpr uint8_t VK_RSHIFT_ = 0xA1;
    inline constexpr uint8_t VK_LCONTROL_ = 0xA2;
    inline constexpr uint8_t VK_RCONTROL_ = 0xA3;
    inline constexpr uint8_t VK_LMENU_ = 0xA4;
    inline constexpr uint8_t VK_RMENU_ = 0xA5;
    inline constexpr uint8_t VK_LWIN_ = 0x5B;
    inline constexpr uint8_t VK_RWIN_ = 0x5C;

    inline constexpr std::array<uint8_t, 8> kModifierKeys{ VK_LSHIFT_, VK_RSHIFT_, VK_LCONTROL_, VK_RCONTROL_, VK_LMENU_, VK_RMENU_, VK_LWIN_, VK_RWIN_ };

    // Tracks physical key state as seen by the low-level hook (swallowed keys never reach the
    // system key state, so GetAsyncKeyState is not reliable while forwarding).
    class KeyStateTracker
    {
    public:
        KeyStateTracker() = default;
        KeyStateTracker(const KeyStateTracker&) = delete;
        KeyStateTracker& operator=(const KeyStateTracker&) = delete;

        void Update(uint32_t vk, bool down) noexcept
        {
            if (vk >= 256)
            {
                return;
            }
            const uint64_t bit = uint64_t{ 1 } << (vk % 64);
            auto& word = m_words.at(vk / 64);
            if (down)
            {
                word.fetch_or(bit);
            }
            else
            {
                word.fetch_and(~bit);
            }
        }
        bool IsDown(uint32_t vk) const noexcept
        {
            return vk < 256 && (m_words.at(vk / 64).load() & (uint64_t{ 1 } << (vk % 64))) != 0;
        }
        bool Ctrl() const noexcept { return IsDown(VK_LCONTROL_) || IsDown(VK_RCONTROL_) || IsDown(VK_CONTROL_); }
        bool Alt() const noexcept { return IsDown(VK_LMENU_) || IsDown(VK_RMENU_) || IsDown(VK_MENU_); }
        bool Shift() const noexcept { return IsDown(VK_LSHIFT_) || IsDown(VK_RSHIFT_) || IsDown(VK_SHIFT_); }
        bool Win() const noexcept { return IsDown(VK_LWIN_) || IsDown(VK_RWIN_); }
        std::vector<uint8_t> HeldModifiers() const
        {
            std::vector<uint8_t> out;
            for (const auto vk : kModifierKeys)
            {
                if (IsDown(vk))
                {
                    out.push_back(vk);
                }
            }
            return out;
        }
        std::vector<uint8_t> HeldKeys() const
        {
            std::vector<uint8_t> out;
            for (uint32_t vk = 1; vk < 256; ++vk)
            {
                if (IsDown(vk))
                {
                    out.push_back(static_cast<uint8_t>(vk));
                }
            }
            return out;
        }
        void Clear() noexcept
        {
            for (auto& w : m_words)
            {
                w.store(0);
            }
        }

    private:
        std::array<std::atomic<uint64_t>, 4> m_words{};
    };

    // ---- Hotkeys ---------------------------------------------------------------------------------
    struct ModifierState
    {
        bool win = false;
        bool ctrl = false;
        bool alt = false;
        bool shift = false;
    };

    // Key-down of `code` with exactly the configured Win/Ctrl/Alt/Shift state. Unassigned (code 0) never matches.
    inline bool HotkeyMatches(const mwb::HotkeySettings& hk, uint32_t vk, const ModifierState& m) noexcept
    {
        if (hk.code <= 0 || hk.code > 255 || static_cast<uint32_t>(hk.code) != vk)
        {
            return false;
        }
        return hk.win == m.win && hk.ctrl == m.ctrl && hk.alt == m.alt && hk.shift == m.shift;
    }

    static_assert(mwb::SwitchMachineShortcutCount == mwb::MAX_MACHINE, "one switch shortcut per matrix slot");

    // Configured "switch to machine N" shortcut (default Ctrl+Alt+F1..F4) -> matrix slot index.
    inline std::optional<size_t> SwitchMachineSlot(const mwb::SwitchMachineShortcuts& shortcuts, uint32_t vk, const ModifierState& m) noexcept
    {
        for (size_t i = 0; i < shortcuts.size(); ++i)
        {
            if (HotkeyMatches(shortcuts[i], vk, m))
            {
                return i;
            }
        }
        return std::nullopt;
    }

    // Cycles forward through reachable machines (local + connected peers) in matrix order with wrap-around.
    inline std::optional<uint32_t> NextCycleMachineTarget(
        const mwb::MachineMatrix& matrix,
        std::wstring_view localName,
        uint32_t localId,
        uint32_t currentDesId,
        const std::vector<std::pair<std::wstring, uint32_t>>& connectedPeers)
    {
        std::vector<uint32_t> candidates;
        auto pushUnique = [&candidates](uint32_t id) {
            if (id == 0)
            {
                return;
            }
            for (const uint32_t existing : candidates)
            {
                if (existing == id)
                {
                    return;
                }
            }
            candidates.push_back(id);
        };

        for (size_t i = 0; i < mwb::MAX_MACHINE; ++i)
        {
            const std::wstring_view name = mwb::Trim(matrix.slots[i]);
            if (name.empty())
            {
                continue;
            }
            if (mwb::EqualsIgnoreCase(name, localName))
            {
                pushUnique(localId);
            }
            else
            {
                for (const auto& [peerName, peerId] : connectedPeers)
                {
                    if (mwb::EqualsIgnoreCase(name, peerName))
                    {
                        pushUnique(peerId);
                        break;
                    }
                }
            }
        }

        pushUnique(localId);
        for (const auto& [peerName, peerId] : connectedPeers)
        {
            (void)peerName;
            pushUnique(peerId);
        }

        if (candidates.size() < 2)
        {
            return std::nullopt;
        }
        if (currentDesId == mwb::ID_ALL)
        {
            return localId != 0 ? localId : candidates[0];
        }

        const uint32_t effectiveCurrent = (currentDesId == 0) ? localId : currentDesId;
        for (size_t i = 0; i < candidates.size(); ++i)
        {
            if (candidates[i] == effectiveCurrent)
            {
                return candidates[(i + 1) % candidates.size()];
            }
        }
        return candidates[0];
    }

    // ---- Easy Mouse gating -------------------------------------------------------------------------
    constexpr bool EasyMouseAllows(int easyMouse, const ModifierState& m) noexcept
    {
        switch (easyMouse)
        {
        case static_cast<int>(mwb::EasyMouseMode::Enable):
            return true;
        case static_cast<int>(mwb::EasyMouseMode::Ctrl):
            return m.ctrl;
        case static_cast<int>(mwb::EasyMouseMode::Shift):
            return m.shift;
        default:
            return false;
        }
    }

    // ---- Coordinates -------------------------------------------------------------------------------
    constexpr int32_t ClampUniversal(int64_t v) noexcept
    {
        return static_cast<int32_t>(v < 0 ? 0 : (v > 65535 ? 65535 : v));
    }

    constexpr int32_t ToUniversal(int32_t px, int32_t origin, int32_t extent) noexcept
    {
        if (extent <= 1)
        {
            return 0;
        }
        return ClampUniversal((static_cast<int64_t>(px) - origin) * 65535 / (static_cast<int64_t>(extent) - 1));
    }

    constexpr int32_t FromUniversal(int32_t u, int32_t origin, int32_t extent) noexcept
    {
        if (extent <= 1)
        {
            return origin;
        }
        const int64_t cu = ClampUniversal(u);
        return static_cast<int32_t>(origin + cu * (static_cast<int64_t>(extent) - 1) / 65535);
    }

    // Universal delta for a pixel delta on a screen of `extent` pixels.
    constexpr int64_t PixelDeltaToUniversal(int32_t delta, int32_t extent) noexcept
    {
        if (extent <= 0)
        {
            return 0;
        }
        return static_cast<int64_t>(delta) * 65535 / extent;
    }

    // ---- Edge detection (§10) -------------------------------------------------------------------
    // Returns the direction of the desktop edge `pt` touches (within SKIP_PIXELS), if any.
    constexpr std::optional<mwb::Direction> DetectEdge(const Point& pt, const Rect& desktop) noexcept
    {
        if (desktop.Width() <= 0 || desktop.Height() <= 0)
        {
            return std::nullopt;
        }
        if (pt.x <= desktop.left + mwb::SKIP_PIXELS - 1)
        {
            return mwb::Direction::Left;
        }
        if (pt.x >= desktop.right - mwb::SKIP_PIXELS)
        {
            return mwb::Direction::Right;
        }
        if (pt.y <= desktop.top + mwb::SKIP_PIXELS - 1)
        {
            return mwb::Direction::Up;
        }
        if (pt.y >= desktop.bottom - mwb::SKIP_PIXELS)
        {
            return mwb::Direction::Down;
        }
        return std::nullopt;
    }

    // Universal-coordinate edge detection (controller tracking a remote cursor).
    constexpr std::optional<mwb::Direction> DetectUniversalEdge(int32_t ux, int32_t uy, int64_t dx, int64_t dy) noexcept
    {
        if (ux <= 0 && dx < 0)
        {
            return mwb::Direction::Left;
        }
        if (ux >= 65535 && dx > 0)
        {
            return mwb::Direction::Right;
        }
        if (uy <= 0 && dy < 0)
        {
            return mwb::Direction::Up;
        }
        if (uy >= 65535 && dy > 0)
        {
            return mwb::Direction::Down;
        }
        return std::nullopt;
    }

    constexpr bool IsNearCorner(const Point& pt, const Rect& r, int pixels = mwb::SCREEN_CORNER_BLOCK_PIXELS) noexcept
    {
        const bool nearX = pt.x < r.left + pixels || pt.x >= r.right - pixels;
        const bool nearY = pt.y < r.top + pixels || pt.y >= r.bottom - pixels;
        return nearX && nearY;
    }

    // Universal entry point on the opposite edge after moving in `dir`; the other axis is kept.
    constexpr Point EntryPointUniversal(mwb::Direction dir, int32_t ux, int32_t uy) noexcept
    {
        // JUMP_PIXELS expressed in universal units (approx. a few pixels on any screen).
        constexpr int32_t jump = 64;
        switch (dir)
        {
        case mwb::Direction::Left:
            return { 65535 - jump, ClampUniversal(uy) };
        case mwb::Direction::Right:
            return { jump, ClampUniversal(uy) };
        case mwb::Direction::Up:
            return { ClampUniversal(ux), 65535 - jump };
        case mwb::Direction::Down:
        default:
            return { ClampUniversal(ux), jump };
        }
    }

    // Parking point for a cursor hidden by a remote controller (§2.5).
    constexpr Point ParkingPoint(const Rect& primary, bool hideAtScreenEdge) noexcept
    {
        const int32_t cx = primary.left + primary.Width() / 2;
        const int32_t cy = hideAtScreenEdge ? primary.top + 4 : primary.top + primary.Height() / 2;
        return { cx, cy };
    }

    // ---- Matrix ----------------------------------------------------------------------------------
    inline mwb::MachineMatrix MatrixFromSettings(const mwb::MwbSettings& s)
    {
        mwb::MachineMatrix m;
        for (size_t i = 0; i < mwb::MAX_MACHINE && i < s.machineMatrixString.size(); ++i)
        {
            m.slots[i] = std::wstring(mwb::Trim(s.machineMatrixString[i]));
        }
        m.oneRow = s.matrixOneRow;
        m.circle = s.wrapMouse;
        return m;
    }

    inline std::vector<std::wstring> MatrixToSettings(const mwb::MachineMatrix& m)
    {
        return std::vector<std::wstring>(m.slots.begin(), m.slots.end());
    }

    // Puts `name` into the first empty slot if it is not present. Returns true if changed.
    inline bool EnsureInMatrix(mwb::MachineMatrix& m, std::wstring_view name)
    {
        const std::wstring_view trimmed = mwb::Trim(name);
        if (trimmed.empty() || m.Contains(trimmed))
        {
            return false;
        }
        for (auto& slot : m.slots)
        {
            if (slot.empty())
            {
                slot = std::wstring(trimmed);
                return true;
            }
        }
        return false;
    }

    // ---- Misc ------------------------------------------------------------------------------------
    // Process name exclusion check (case-insensitive, ".exe" optional on either side).
    inline bool IsExcludedApp(std::wstring_view processName, const std::vector<std::wstring>& excluded)
    {
        auto stripExe = [](std::wstring_view s) {
            s = mwb::Trim(s);
            if (s.size() > 4 && mwb::EqualsIgnoreCaseAscii(s.substr(s.size() - 4), L".exe"))
            {
                s = s.substr(0, s.size() - 4);
            }
            return s;
        };
        const auto name = stripExe(processName);
        for (const auto& e : excluded)
        {
            const auto ex = stripExe(e);
            if (!ex.empty() && mwb::EqualsIgnoreCase(name, ex))
            {
                return true;
            }
        }
        return false;
    }

    // Name2IP: policy mappings would come first; the tailored build has none, so only user mappings.
    inline std::wstring ResolveConnectTarget(std::wstring_view name2Ip, std::wstring_view machineName)
    {
        if (auto ip = mwb::LookupName2Ip(name2Ip, machineName))
        {
            return *ip;
        }
        return std::wstring(machineName);
    }
}
