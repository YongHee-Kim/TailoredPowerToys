#include "pch.h"

#include "InputHooks.h"

#include "Constants.h"

#include <common/logger/logger.h>

namespace mwbrt
{
    namespace
    {
        std::atomic<HHOOK> g_mouseHook{ nullptr };
        std::atomic<HHOOK> g_keyboardHook{ nullptr };
        InputHooks::MouseHandler g_mouseHandler;
        InputHooks::KeyboardHandler g_keyboardHandler;

        LRESULT CALLBACK MouseProc(int code, WPARAM wParam, LPARAM lParam)
        {
            if (code == HC_ACTION && lParam != 0)
            {
                const auto& data = *reinterpret_cast<const MSLLHOOKSTRUCT*>(lParam);
                if (data.dwExtraInfo != kInjectedTag && g_mouseHandler)
                {
                    try
                    {
                        if (g_mouseHandler(wParam, data))
                        {
                            return 1;
                        }
                    }
                    catch (...)
                    {
                    }
                }
            }
            return CallNextHookEx(nullptr, code, wParam, lParam);
        }

        LRESULT CALLBACK KeyboardProc(int code, WPARAM wParam, LPARAM lParam)
        {
            if (code == HC_ACTION && lParam != 0)
            {
                const auto& data = *reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
                if (data.dwExtraInfo != kInjectedTag && g_keyboardHandler)
                {
                    try
                    {
                        if (g_keyboardHandler(wParam, data))
                        {
                            return 1;
                        }
                    }
                    catch (...)
                    {
                    }
                }
            }
            return CallNextHookEx(nullptr, code, wParam, lParam);
        }
    }

    InputHooks::~InputHooks()
    {
        Stop();
    }

    bool InputHooks::Start(MouseHandler mouse, KeyboardHandler keyboard)
    {
        if (m_thread.joinable())
        {
            return true;
        }
        g_mouseHandler = std::move(mouse);
        g_keyboardHandler = std::move(keyboard);

        wil::unique_event_nothrow ready;
        if (FAILED(ready.create(wil::EventOptions::ManualReset)))
        {
            Logger::error("MWB: failed to create hook startup event");
            return false;
        }
        std::atomic<bool> ok{ false };
        m_thread = std::thread([&ready, &ok, this]() {
            MSG msg{};
            PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE); // create the queue
            m_threadId = GetCurrentThreadId();
            const HMODULE module = GetModuleHandleW(nullptr);
            g_mouseHook.store(SetWindowsHookExW(WH_MOUSE_LL, MouseProc, module, 0));
            g_keyboardHook.store(SetWindowsHookExW(WH_KEYBOARD_LL, KeyboardProc, module, 0));
            ok.store(g_mouseHook.load() != nullptr && g_keyboardHook.load() != nullptr);
            ready.SetEvent();
            while (GetMessageW(&msg, nullptr, 0, 0) > 0)
            {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            EmergencyUnhook();
        });
        WaitForSingleObject(ready.get(), 5000);
        if (!ok.load())
        {
            Logger::error("MWB: SetWindowsHookExW failed: {}", GetLastError());
        }
        else
        {
            Logger::info("MWB: input hooks started (thread {})", m_threadId);
        }
        return ok.load();
    }

    void InputHooks::Stop() noexcept
    {
        if (!m_thread.joinable())
        {
            return;
        }
        if (m_threadId != 0)
        {
            PostThreadMessageW(m_threadId, WM_QUIT, 0, 0);
        }
        // Bounded wait; unhook from here regardless so input is never left swallowed.
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(kThreadJoinMs);
        const HANDLE h = m_thread.native_handle();
        const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
        if (WaitForSingleObject(h, static_cast<DWORD>(remaining > 0 ? remaining : 0)) == WAIT_OBJECT_0)
        {
            m_thread.join();
        }
        else
        {
            EmergencyUnhook();
            m_thread.detach();
        }
        m_threadId = 0;
    }

    void InputHooks::EmergencyUnhook() noexcept
    {
        if (HHOOK h = g_mouseHook.exchange(nullptr))
        {
            UnhookWindowsHookEx(h);
        }
        if (HHOOK h = g_keyboardHook.exchange(nullptr))
        {
            UnhookWindowsHookEx(h);
        }
    }
}
