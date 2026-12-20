#pragma once

// Pair / Setup dialog (runtime spec §2.8): Dear ImGui (Win32 + D3D11) on its own thread/window.

#include <windows.h>

#include <atomic>
#include <thread>

namespace mwbrt
{
    class App;

    class PairingDialog
    {
    public:
        explicit PairingDialog(App& app);
        ~PairingDialog();
        PairingDialog(const PairingDialog&) = delete;
        PairingDialog& operator=(const PairingDialog&) = delete;

        // Opens the dialog (or brings it to the front).
        void Show();
        // Closes the dialog and joins its thread (bounded).
        void Close() noexcept;

    private:
        void ThreadMain();

        App& m_app;
        std::thread m_thread;
        std::atomic<HWND> m_hwnd{ nullptr };
        std::atomic<bool> m_finished{ true };
    };
}
