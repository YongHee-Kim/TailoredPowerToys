#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace zoomit_sync
{
    struct HotkeyValue
    {
        bool win = false;
        bool ctrl = false;
        bool alt = false;
        bool shift = false;
        uint32_t code = 0;

        bool operator==(const HotkeyValue&) const = default;
    };

    // Converts a PowerToys hotkey chord to ZoomIt's Registry DWORD encoding:
    // code == 0 -> 0; otherwise (code & 0xFF) | (HOTKEYF_* << 8).
    uint32_t EncodeZoomItHotkeyDword(const HotkeyValue& hk) noexcept;

    // Extracts ZoomIt hotkey values present in a PowerToys settings JSON string.
    // Tolerates both wrapped { "value": { ... } } and bare hotkey objects.
    // Only keys in ZoomIt's recognized hotkey table are returned.
    std::vector<std::pair<std::wstring, uint32_t>> ParseZoomItHotkeysFromJson(std::wstring_view jsonText);

    // Writes the parsed hotkey DWORDs into HKCU\Software\Sysinternals\ZoomIt (or custom subkey for tests).
    // Returns the number of DWORD values written.
    size_t SyncZoomItHotkeysJsonToRegistry(std::wstring_view jsonText, const wchar_t* registrySubKey = L"Software\\Sysinternals\\ZoomIt");

    // Reads %LOCALAPPDATA%\Microsoft\PowerToys\ZoomIt\settings.json (if present) and syncs hotkeys to Registry.
    size_t SyncZoomItHotkeysFileToRegistry(const std::wstring& filePath);
}
