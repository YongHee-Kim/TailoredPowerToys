#pragma once

#include <string>
#include <vector>

struct ShortcutGuideSettings
{
    std::wstring hotkey = L"win+shift+/";
    std::wstring disabledApps;
    bool shouldReactToPressedWinKey = false;
};

namespace ShortcutGuide
{
    // Missing or malformed fields keep their defaults.
    ShortcutGuideSettings LoadSettings();

    bool IsAppDisabled(const ShortcutGuideSettings& settings, const std::wstring& exePath);
}
