#pragma once

// Settings model (§13): %LOCALAPPDATA%\Microsoft\PowerToys\MouseWithoutBorders\settings.json
// Tolerant reader, unknown-key preserving atomic writer, legacy hotkey migration.

#include "Json.h"

#include <array>
#include <string>
#include <vector>

namespace mwb
{
    struct HotkeySettings
    {
        bool win = false;
        bool ctrl = false;
        bool alt = false;
        bool shift = false;
        int code = 0;
        std::wstring key; // display string: ignored on read, derived from code on write when empty

        bool operator==(const HotkeySettings&) const = default;
        static HotkeySettings WinCtrlAlt(int code);
        static HotkeySettings CtrlAlt(int code);
        static HotkeySettings Unassigned() { return {}; }
        // Legacy integer (VK) migration: A-Z -> ctrl+alt+code; otherwise unassigned.
        static HotkeySettings FromLegacyVk(int64_t vk);
    };

    // One "switch to machine N" shortcut per matrix slot (== MAX_MACHINE).
    inline constexpr size_t SwitchMachineShortcutCount = 4;
    using SwitchMachineShortcuts = std::array<HotkeySettings, SwitchMachineShortcutCount>;

    // Ctrl+Alt+(firstVk + i) per slot; firstVk <= 0 (legacy "disabled") -> all unassigned.
    SwitchMachineShortcuts DefaultSwitchMachineShortcuts(int firstVk = 0x70);

    // "SwitchToMachine1Shortcut" .. "SwitchToMachine4Shortcut".
    std::string SwitchMachineShortcutKey(size_t index);

    enum class EasyMouseMode : int
    {
        Disable = 0,
        Enable = 1,
        Ctrl = 2,
        Shift = 3,
    };

    struct MwbSettings
    {
        std::wstring securityKey;
        bool useService = false;
        bool allowNonConsoleSessions = false;
        bool showOriginalUI = false;
        bool wrapMouse = true;
        bool shareClipboard = true;
        bool transferFile = true;
        bool hideMouseAtScreenEdge = true;
        bool drawMouseCursor = true;
        bool validateRemoteMachineIP = false;
        bool sameSubnetOnly = false;
        bool blockScreenSaverOnOtherMachines = true;
        bool moveMouseRelatively = false;
        bool blockMouseAtScreenCorners = false;
        bool showClipboardAndNetworkStatusMessages = false;
        std::vector<std::wstring> machineMatrixString;
        std::wstring machinePool = L":,:,:,:";
        bool matrixOneRow = true;
        int easyMouse = 1;
        bool disableEasyMouseWhenForegroundWindowIsFullscreen = true;
        std::vector<std::wstring> easyMouseFullscreenSwitchBlockExcludedApps;
        int64_t machineId = 0;
        int64_t lastX = 0;
        int64_t lastY = 0;
        int64_t packageId = 0;
        bool firstRun = false;
        int hotKeySwitchMachine = 0x70;
        HotkeySettings toggleEasyMouseShortcut = HotkeySettings::WinCtrlAlt(69);
        HotkeySettings lockMachineShortcut = HotkeySettings::WinCtrlAlt(76);
        HotkeySettings reconnectShortcut = HotkeySettings::WinCtrlAlt(82);
        HotkeySettings switch2AllPCShortcut = HotkeySettings::Unassigned();
        HotkeySettings cycleMachineShortcut = HotkeySettings::Unassigned();
        // Defaults derive from the legacy HotKeySwitchMachine when the keys are absent.
        SwitchMachineShortcuts switchMachineShortcuts = DefaultSwitchMachineShortcuts();
        int tcpPort = 15100;
        bool drawMouseEx = true;
        std::wstring name2IP;
        bool firstCtrlShiftS = false;
        std::wstring deviceID;

        // Runtime matrix-circle flag (not in the PowerToys JSON).
        bool matrixCircle = false;

        bool operator==(const MwbSettings&) const = default;
    };

    class SettingsStore
    {
    public:
        static constexpr std::string_view ModuleName = "MouseWithoutBorders";
        static constexpr std::string_view CurrentVersion = "1.1";

        // Default path: %LOCALAPPDATA%\Microsoft\PowerToys\MouseWithoutBorders\settings.json
        static std::wstring DefaultPath();

        // Never throws; missing file / bad JSON -> defaults.
        static SettingsStore LoadFromFile(const std::wstring& path);
        static SettingsStore LoadFromJson(std::string_view utf8Json);

        // Serialized document (unknown keys preserved, legacy keys dropped, version 1.1).
        std::string ToJson() const;
        // Atomic write: temp sibling + MoveFileExW(MOVEFILE_REPLACE_EXISTING). Creates the directory.
        bool SaveToFile(const std::wstring& path) const;

        MwbSettings settings;
        bool migratedFromLegacy = false;
        bool loadedFromFile = false;

    private:
        json::Value m_document; // original document for unknown-key preservation
    };
}
