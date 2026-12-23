#pragma once

#include <windows.h>

#include <optional>
#include <string>

namespace ShortcutGuide
{
    struct FocusedApp
    {
        std::wstring exePath;
        std::wstring exeName;
        std::wstring displayName;
        std::wstring version;
    };

    // Returns nothing for the desktop, taskbar, Start and Search, where only Windows shortcuts apply.
    std::optional<FocusedApp> DetectFocusedApp(HWND foregroundWindow);
    FocusedApp DescribeExecutable(const std::wstring& exePath);

    // Replaces known folders with variables such as %LOCALAPPDATA%, so prompts do not carry the user name.
    std::wstring PathWithVariables(const std::wstring& path);
}
