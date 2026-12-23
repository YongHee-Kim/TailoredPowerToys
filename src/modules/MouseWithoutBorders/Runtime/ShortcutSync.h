#pragma once

#include <windows.h>

#include <cstddef>
#include <string>
#include <string_view>

namespace mwbrt
{
    struct ShortcutApplyResult
    {
        bool ok = false;
        size_t shortcutsApplied = 0;
        size_t modulesUpdated = 0;
        std::wstring error;
    };

    // Exports all PowerToys module shortcut/hotkey values (from SettingsGui::GetShortcutRows)
    // under `rootSettingsFolder` into a compact UTF-8 JSON snapshot.
    std::string ExportShortcutsSnapshotJson(const std::wstring& rootSettingsFolder);

    // Applies a received shortcut snapshot JSON to the module settings.json files under
    // `rootSettingsFolder`, preserving all non-shortcut settings. When `notifySenderHwnd` is
    // non-null, notifies the PowerToys Runner via WM_COPYDATA so running modules reload live.
    ShortcutApplyResult ApplyShortcutsSnapshotJson(
        const std::wstring& rootSettingsFolder,
        std::string_view snapshotJson,
        HWND notifySenderHwnd);
}
