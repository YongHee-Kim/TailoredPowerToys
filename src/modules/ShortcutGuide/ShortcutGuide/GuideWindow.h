#pragma once

#include "FocusedApp.h"
#include "GuideStore.h"

#include <windows.h>

#include <optional>
#include <string>

namespace ShortcutGuide
{
    struct GuideWindowOptions
    {
        HINSTANCE instance = nullptr;
        HWND foregroundWindow = nullptr; // The guide opens on this window's monitor.
        std::optional<FocusedApp> app;
        bool openedByHoldingWin = false;
        HANDLE exitEvent = nullptr;
        HANDLE runnerProcess = nullptr;
    };

    // Shows the guide and returns when it closes. Returns the reason, for telemetry and logs.
    std::wstring RunGuideWindow(const GuideWindowOptions& options, GuideStore& store);
}
