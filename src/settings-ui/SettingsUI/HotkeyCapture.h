#pragma once

#include "Hotkey.h"

#include <windows.h>
#include <cstddef>
#include <cstdint>

namespace SettingsGui
{
    inline constexpr UINT WM_APP_CAPTURE_CHANGED = WM_APP + 102;

    enum class CaptureResult : uint8_t
    {
        None,
        Committed,
        Cleared,
        Canceled
    };

    struct CaptureOutcome
    {
        CaptureResult result = CaptureResult::None;
        size_t rowIndex = 0;
        HotkeyChord chord{};
    };

    class HotkeyCapture
    {
    public:
        static constexpr int64_t kTimeoutMs = 15000;

        HotkeyCapture() noexcept = default;
        ~HotkeyCapture() noexcept;

        HotkeyCapture(const HotkeyCapture&) = delete;
        HotkeyCapture& operator=(const HotkeyCapture&) = delete;

        bool Begin(HWND ownerHwnd, size_t rowIndex) noexcept;
        void Cancel() noexcept;
        void Tick() noexcept;

        bool IsActive() const noexcept { return m_active; }
        bool IsCapturingRow(size_t rowIndex) const noexcept { return m_active && m_rowIndex == rowIndex; }
        size_t ActiveRowIndex() const noexcept { return m_rowIndex; }

        HotkeyChord GetHeldModifiers() const noexcept;
        CaptureOutcome ConsumeOutcome() noexcept;

    private:
        void Complete(CaptureResult result, const HotkeyChord& chord) noexcept;
        void InstallHook() noexcept;
        void RemoveHook() noexcept;
        void SeedModifiersFromAsyncState() noexcept;
        void UpdateModifierState(uint32_t vk, bool isDown) noexcept;
        static LRESULT CALLBACK LowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam);
        static int64_t SteadyNowMs() noexcept;

        static inline HotkeyCapture* s_activeInstance = nullptr;

        HWND m_ownerHwnd = nullptr;
        HHOOK m_hook = nullptr;
        bool m_active = false;
        size_t m_rowIndex = 0;
        int64_t m_startedMs = 0;

        bool m_lwin = false;
        bool m_rwin = false;
        bool m_lctrl = false;
        bool m_rctrl = false;
        bool m_lalt = false;
        bool m_ralt = false;
        bool m_lshift = false;
        bool m_rshift = false;

        CaptureOutcome m_outcome{};
    };

    bool ProbeSystemHotkeyConflict(const HotkeyChord& chord) noexcept;
}
