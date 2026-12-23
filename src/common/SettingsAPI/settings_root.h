#pragma once

namespace PTSettingsHelper
{
    // Folder under %LOCALAPPDATA% (and LocalLow for the File Explorer handlers) that holds all
    // settings and logs. Stock PowerToys uses Microsoft\PowerToys, so the two don't share files.
    // This header has no dependencies, so modules that don't link SettingsAPI can use it too.
    inline constexpr wchar_t settings_root_folder[] = L"TailoredPowerToys";
}
