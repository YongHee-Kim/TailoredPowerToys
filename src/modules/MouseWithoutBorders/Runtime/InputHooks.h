#pragma once

// WH_MOUSE_LL / WH_KEYBOARD_LL hooks on a dedicated thread with its own message loop (keeps hook
// latency independent of the UI thread). Our own injected input (dwExtraInfo == kInjectedTag) is
// skipped before reaching the handlers.

#include <windows.h>

#include <functional>
#include <thread>

namespace mwbrt
{
    class InputHooks
    {
    public:
        // Return true to swallow the event.
        using MouseHandler = std::function<bool(WPARAM message, const MSLLHOOKSTRUCT& data)>;
        using KeyboardHandler = std::function<bool(WPARAM message, const KBDLLHOOKSTRUCT& data)>;

        InputHooks() = default;
        ~InputHooks();
        InputHooks(const InputHooks&) = delete;
        InputHooks& operator=(const InputHooks&) = delete;

        bool Start(MouseHandler mouse, KeyboardHandler keyboard);
        void Stop() noexcept;
        bool Running() const noexcept { return m_threadId != 0; }

        // Async-signal-safe-ish removal used by the unhandled exception filter.
        static void EmergencyUnhook() noexcept;

    private:
        std::thread m_thread;
        DWORD m_threadId = 0;
    };
}
