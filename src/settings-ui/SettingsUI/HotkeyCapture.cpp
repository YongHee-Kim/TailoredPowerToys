#include "pch.h"

#include "HotkeyCapture.h"

namespace SettingsGui
{
    namespace
    {
        constexpr int kSystemHotkeyProbeId = 0x7F51;
    }

    int64_t HotkeyCapture::SteadyNowMs() noexcept
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
    }

    HotkeyCapture::~HotkeyCapture() noexcept
    {
        Cancel();
    }

    bool HotkeyCapture::Begin(HWND ownerHwnd, size_t rowIndex) noexcept
    {
        Cancel();

        m_ownerHwnd = ownerHwnd;
        m_rowIndex = rowIndex;
        m_outcome = {};
        m_startedMs = SteadyNowMs();
        SeedModifiersFromAsyncState();
        InstallHook();
        if (m_hook == nullptr)
        {
            return false;
        }

        m_active = true;
        s_activeInstance = this;
        return true;
    }

    void HotkeyCapture::Cancel() noexcept
    {
        if (m_active)
        {
            Complete(CaptureResult::Canceled, HotkeyChord{});
            return;
        }
        RemoveHook();
        if (s_activeInstance == this)
        {
            s_activeInstance = nullptr;
        }
    }

    void HotkeyCapture::Tick() noexcept
    {
        if (!m_active)
        {
            return;
        }
        if (SteadyNowMs() - m_startedMs >= kTimeoutMs)
        {
            Complete(CaptureResult::Canceled, HotkeyChord{});
        }
    }

    HotkeyChord HotkeyCapture::GetHeldModifiers() const noexcept
    {
        return HotkeyChord{
            .win = m_lwin || m_rwin,
            .ctrl = m_lctrl || m_rctrl,
            .alt = m_lalt || m_ralt,
            .shift = m_lshift || m_rshift,
            .code = 0U
        };
    }

    CaptureOutcome HotkeyCapture::ConsumeOutcome() noexcept
    {
        CaptureOutcome out = m_outcome;
        m_outcome = {};
        return out;
    }

    void HotkeyCapture::Complete(CaptureResult result, const HotkeyChord& chord) noexcept
    {
        m_outcome.result = result;
        m_outcome.rowIndex = m_rowIndex;
        m_outcome.chord = chord;
        m_active = false;
        RemoveHook();
        if (s_activeInstance == this)
        {
            s_activeInstance = nullptr;
        }
        if (m_ownerHwnd != nullptr)
        {
            PostMessageW(m_ownerHwnd, WM_APP_CAPTURE_CHANGED, 0, 0);
        }
    }

    void HotkeyCapture::InstallHook() noexcept
    {
        if (m_hook != nullptr)
        {
            return;
        }
        m_hook = SetWindowsHookExW(
            WH_KEYBOARD_LL,
            &HotkeyCapture::LowLevelKeyboardProc,
            GetModuleHandleW(nullptr),
            0);
    }

    void HotkeyCapture::RemoveHook() noexcept
    {
        if (m_hook != nullptr)
        {
            UnhookWindowsHookEx(m_hook);
            m_hook = nullptr;
        }
    }

    void HotkeyCapture::SeedModifiersFromAsyncState() noexcept
    {
        m_lwin = (GetAsyncKeyState(VK_LWIN) & 0x8000) != 0;
        m_rwin = (GetAsyncKeyState(VK_RWIN) & 0x8000) != 0;
        m_lctrl = (GetAsyncKeyState(VK_LCONTROL) & 0x8000) != 0;
        m_rctrl = (GetAsyncKeyState(VK_RCONTROL) & 0x8000) != 0;
        m_lalt = (GetAsyncKeyState(VK_LMENU) & 0x8000) != 0;
        m_ralt = (GetAsyncKeyState(VK_RMENU) & 0x8000) != 0;
        m_lshift = (GetAsyncKeyState(VK_LSHIFT) & 0x8000) != 0;
        m_rshift = (GetAsyncKeyState(VK_RSHIFT) & 0x8000) != 0;
    }

    void HotkeyCapture::UpdateModifierState(uint32_t vk, bool isDown) noexcept
    {
        switch (vk)
        {
        case VK_LWIN:     m_lwin = isDown; break;
        case VK_RWIN:     m_rwin = isDown; break;
        case VK_LCONTROL: m_lctrl = isDown; break;
        case VK_RCONTROL: m_rctrl = isDown; break;
        case VK_CONTROL:  m_lctrl = isDown; m_rctrl = isDown; break;
        case VK_LMENU:    m_lalt = isDown; break;
        case VK_RMENU:    m_ralt = isDown; break;
        case VK_MENU:     m_lalt = isDown; m_ralt = isDown; break;
        case VK_LSHIFT:   m_lshift = isDown; break;
        case VK_RSHIFT:   m_rshift = isDown; break;
        case VK_SHIFT:    m_lshift = isDown; m_rshift = isDown; break;
        default: break;
        }
    }

    LRESULT CALLBACK HotkeyCapture::LowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam)
    {
        HotkeyCapture* self = s_activeInstance;
        if (nCode != HC_ACTION || self == nullptr || !self->m_active)
        {
            return CallNextHookEx(nullptr, nCode, wParam, lParam);
        }

        if (SteadyNowMs() - self->m_startedMs >= kTimeoutMs)
        {
            self->Complete(CaptureResult::Canceled, HotkeyChord{});
            return CallNextHookEx(nullptr, nCode, wParam, lParam);
        }

        const auto* kbd = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
        if (kbd == nullptr)
        {
            return CallNextHookEx(nullptr, nCode, wParam, lParam);
        }

        const bool isDown = (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN);
        const bool isUp = (wParam == WM_KEYUP || wParam == WM_SYSKEYUP);
        const uint32_t vk = static_cast<uint32_t>(kbd->vkCode);

        if (IsModifierVk(vk))
        {
            if (isDown || isUp)
            {
                self->UpdateModifierState(vk, isDown);
                if (self->m_ownerHwnd != nullptr)
                {
                    PostMessageW(self->m_ownerHwnd, WM_APP_CAPTURE_CHANGED, 0, 0);
                }
            }
            // Swallow modifier events so Win+... chords do not trigger shell shortcuts.
            return 1;
        }

        if (!isDown)
        {
            return 1;
        }

        const HotkeyChord held = self->GetHeldModifiers();
        const bool anyMod = HasAnyModifier(held);

        if (!anyMod && vk == VK_ESCAPE)
        {
            self->Complete(CaptureResult::Canceled, HotkeyChord{});
            return 1;
        }

        if (!anyMod && (vk == VK_BACK || vk == VK_DELETE))
        {
            self->Complete(CaptureResult::Cleared, HotkeyChord{});
            return 1;
        }

        const HotkeyChord candidate{
            .win = held.win,
            .ctrl = held.ctrl,
            .alt = held.alt,
            .shift = held.shift,
            .code = vk
        };

        if (IsValidBinding(candidate))
        {
            self->Complete(CaptureResult::Committed, candidate);
        }

        return 1;
    }

    bool ProbeSystemHotkeyConflict(const HotkeyChord& chord) noexcept
    {
        if (IsUnassigned(chord) || !IsValidBinding(chord))
        {
            return false;
        }

        UINT mods = MOD_NOREPEAT;
        if (chord.win)
        {
            mods |= MOD_WIN;
        }
        if (chord.ctrl)
        {
            mods |= MOD_CONTROL;
        }
        if (chord.alt)
        {
            mods |= MOD_ALT;
        }
        if (chord.shift)
        {
            mods |= MOD_SHIFT;
        }

        if (RegisterHotKey(nullptr, kSystemHotkeyProbeId, mods, static_cast<UINT>(chord.code)) != FALSE)
        {
            UnregisterHotKey(nullptr, kSystemHotkeyProbeId);
            return false;
        }

        return GetLastError() == ERROR_HOTKEY_ALREADY_REGISTERED;
    }
}
