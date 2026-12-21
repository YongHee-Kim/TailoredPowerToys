#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <array>
#include <string>
#include <string_view>

namespace SettingsGui
{
    constexpr int kGridRows = 5;
    constexpr int kGridCols = 5;
    constexpr int kGridSlotCount = 25;
    constexpr int kModuleCount = 10;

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
    };

    std::string WideToUtf8(std::wstring_view wide);
    std::wstring Utf8ToWide(std::string_view utf8);

    std::array<ModuleSlotInfo, kGridSlotCount> BuildDefaultGridSlots();
    void ApplyEnabledStatesFromJson(std::array<ModuleSlotInfo, kGridSlotCount>& slots, std::string_view utf8Json);
    std::string ToggleModuleInJson(std::string_view existingUtf8Json, std::wstring_view settingsKey, bool newEnabledValue);
    void RefreshBuiltStatus(std::array<ModuleSlotInfo, kGridSlotCount>& slots, const std::wstring& exeDirectory);
    int CountBuiltModules(const std::array<ModuleSlotInfo, kGridSlotCount>& slots);

    bool ReadFileUtf8(const std::wstring& path, std::string& outUtf8);
    bool WriteFileUtf8Atomic(const std::wstring& path, std::string_view utf8Content);
}
