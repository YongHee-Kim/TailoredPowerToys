#pragma once

// Runtime-wide constants for PowerToys.MouseWithoutBorders.exe.
//
// Deferred in Phase 5 (see docs/specs/mouse-without-borders-runtime.md "Deferred in Phase 5"):
//  - Service mode (UseService / PowerToys.MWB.Service / secure-desktop input): the runtime is an
//    interactive user-session process only; UseService=true is ignored (logged once).
//  - Drag & drop between machines, remote screen capture, the original WinForms UI, DrawMouseEx
//    custom cursor drawing and telemetry. Packets of those types are parsed safely and ignored.
//  - Elevated-window input (UIPI) is an accepted limitation; elevation is never requested.

#include <cstdint>
#include <windows.h>

namespace mwbrt
{
    inline constexpr wchar_t kSingleInstanceMutexName[] = L"Local\\PowerToys.MouseWithoutBorders.SingleInstance";
    inline constexpr wchar_t kExitEventPrefix[] = L"Local\\PowerToys_MWB_Exit_";
    inline constexpr wchar_t kMainWindowClass[] = L"PowerToys.MouseWithoutBorders";
    inline constexpr wchar_t kPairingWindowClass[] = L"PowerToys.MouseWithoutBorders.Pairing";
    inline constexpr wchar_t kAppTitle[] = L"Mouse Without Borders";

    // dwExtraInfo tag for input we inject ourselves ("MWB\n").
    inline constexpr ULONG_PTR kInjectedTag = 0x4D57420A;

    // Window messages (main hidden window).
    inline constexpr UINT WM_APP_TRAY = WM_APP + 1;
    inline constexpr UINT WM_APP_SETTINGS_CHANGED = WM_APP + 2;
    inline constexpr UINT WM_APP_BALLOON = WM_APP + 3;          // lParam = std::wstring* (owned by receiver)
    inline constexpr UINT WM_APP_SET_CLIPBOARD = WM_APP + 4;    // lParam = ClipboardPayload* (owned by receiver)
    inline constexpr UINT WM_APP_MAGIC_READY = WM_APP + 5;      // wParam = generation
    inline constexpr UINT WM_APP_RECONNECT = WM_APP + 6;
    inline constexpr UINT WM_APP_STATUS_CHANGED = WM_APP + 7;
    inline constexpr UINT WM_APP_PERSIST = WM_APP + 8;          // pool/matrix/key changes to persist
    inline constexpr UINT WM_APP_OPEN_PAIRING = WM_APP + 9;

    // Timers.
    inline constexpr UINT_PTR kTickTimerId = 1;          // 100 ms helper tick
    inline constexpr UINT_PTR kSettingsDebounceTimerId = 2;
    inline constexpr UINT_PTR kSessionRetryTimerId = 3;
    inline constexpr UINT kTickMs = 100;
    inline constexpr UINT kSettingsDebounceMs = 250;
    inline constexpr UINT kSessionRetryMs = 5000;

    inline constexpr uint64_t kUpdateClientSocketsMs = 5000;
    inline constexpr uint64_t kHeartbeatMs = 60000;
    inline constexpr uint64_t kForcedHeartbeatMs = 300000;
    inline constexpr uint64_t kPackageIdSaveMs = 60000;
    inline constexpr uint64_t kOwnClipboardWriteIgnoreMs = 1000;
    inline constexpr uint64_t kLockDoublePressMs = 500;
    inline constexpr DWORD kThreadJoinMs = 2000;
    inline constexpr DWORD kByeByeFlushMs = 500;

    inline uint64_t NowMs() noexcept
    {
        return GetTickCount64();
    }
}
