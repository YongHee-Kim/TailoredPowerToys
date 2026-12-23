#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "GridLayout.h"
#include "Hotkey.h"
#include "JsonDoc.h"
#include "ModuleCatalog.h"

#include <common/Themes/overseer.h>

#include <array>
#include <string>
#include <string_view>

namespace SettingsGui
{
    constexpr wchar_t kSettingsWindowClassName[] = L"PowerToys_ImGui_SettingsWindow";
    constexpr wchar_t kRunnerTrayWindowClassName[] = L"PToyTrayIconWindow";
    constexpr UINT kRunnerCmdClosePowerToys = 40001;
    constexpr UINT kRunnerCmdReloadSettings = 40008;

    struct ModuleSlotInfo
    {
        bool occupied = false;
        std::wstring displayName;
        std::wstring settingsKey;
        std::wstring dllFileName;
        bool enabled = true;
        bool built = false;
        bool defaultEnabled = true;
        int atlasIndex = -1;
        IconAccentInfo accent{};
    };

    std::array<ModuleSlotInfo, kGridSlotCount> BuildDefaultGridSlots();
    std::array<ModuleSlotInfo, kGridSlotCount> BuildGridSlotsFromOrder(const GridSlots& order);
    void ApplyEnabledStatesFromJson(std::array<ModuleSlotInfo, kGridSlotCount>& slots, std::string_view utf8Json);
    std::string ToggleModuleInJson(std::string_view existingUtf8Json, std::wstring_view settingsKey, bool newEnabledValue);
    std::string SetColorSchemeInJson(std::string_view existingUtf8Json, Overseer::Preference preference);
    void RefreshBuiltStatus(std::array<ModuleSlotInfo, kGridSlotCount>& slots, const std::wstring& exeDirectory);
    int CountBuiltModules(const std::array<ModuleSlotInfo, kGridSlotCount>& slots);

    HotkeyChord ReadModuleHotkey(std::string_view utf8Json, const ShortcutRowDescriptor& row);
    std::string WriteModuleHotkeyInJson(
        std::string_view existingUtf8Json,
        std::wstring_view moduleKey,
        const ShortcutRowDescriptor& row,
        const HotkeyChord& chord);

    int ReadModuleIntProp(std::string_view utf8Json, const ShortcutRowDescriptor& row);
    std::string WriteModuleIntPropInJson(
        std::string_view existingUtf8Json,
        std::wstring_view moduleKey,
        const ShortcutRowDescriptor& row,
        int value);

    bool ReadModuleBoolProp(std::string_view utf8Json, const ShortcutRowDescriptor& row);
    std::string WriteModuleBoolPropInJson(
        std::string_view existingUtf8Json,
        std::wstring_view moduleKey,
        const ShortcutRowDescriptor& row,
        bool value);

    // Sets every shortcut row of the module to its default and keeps all other settings.
    std::string ResetModuleShortcutsInJson(std::string_view existingUtf8Json, std::wstring_view moduleKey);

    std::string BuildRunnerPowertoysIpcJson(std::wstring_view moduleKey, std::string_view moduleSettingsUtf8);
    std::string BuildRunnerModuleStatusIpcJson(std::wstring_view moduleKey, bool enabled);

    bool ReadFileUtf8(const std::wstring& path, std::string& outUtf8);
    bool WriteFileUtf8Atomic(const std::wstring& path, std::string_view utf8Content);
}
