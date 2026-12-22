#pragma once

#include "AppState.h"

#include <SoundSynth.h>

#include <windows.h>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace SettingsGui::App
{
    int64_t SteadyNowMs() noexcept;

    int Run(HINSTANCE hInstance, int nCmdShow);

    void ShowToast(AppState& state, std::string text, bool isError = false, int64_t durationMs = 2200);
    void PlayUiSound(AppState& state, PowerToys::Sound::SoundId id) noexcept;
    void PlayHoverTick(AppState& state) noexcept;

    void ScheduleUiStateSave(AppState& state) noexcept;
    void FlushUiStateSave(AppState& state, bool force = false);

    void ReloadAllFromDisk(AppState& state);
    void RecomputeConflicts(AppState& state);
    void RebuildShortcutSummaries(AppState& state);
    void RebuildSlotsFromUiState(AppState& state);

    void ApplyLanguagePreference(AppState& state, std::string_view preferredLangTag, bool persist = true);
    const char* LocalizedModuleName(const AppState& state, std::wstring_view settingsKey, const char* fallbackUtf8 = nullptr);
    const char* LocalizedModuleDesc(const AppState& state, std::wstring_view settingsKey, const char* fallbackUtf8 = nullptr);
    const char* LocalizedShortcutLabel(const AppState& state, const ShortcutRowDescriptor& desc);
    const char* LocalizedEnumOption(const AppState& state, const ShortcutRowDescriptor& desc, int value);

    const ModuleSlotInfo* FindSlotByModuleKey(const AppState& state, std::wstring_view moduleKey) noexcept;
    bool IsModuleInstalled(const AppState& state, std::wstring_view moduleKey) noexcept;
    bool IsModuleEnabled(const AppState& state, std::wstring_view moduleKey) noexcept;

    void OpenSettingsJsonInEditor(AppState& state);
    void OpenSettingsFolder(AppState& state);
    void OpenModuleSettingsJson(AppState& state, const std::wstring& moduleKey);
    bool DoesModuleLogFolderExist(const std::wstring& moduleKey);
    void OpenModuleLogFolder(AppState& state, const std::wstring& moduleKey);

    void ResetGridLayout(AppState& state);
    void SwapSlotsAndPersist(AppState& state, int slotA, int slotB);
    void ResetModuleSlotToDefault(AppState& state, const std::wstring& moduleKey);
    void ClosePowerToysAndSettings(AppState& state) noexcept;

    bool ToggleModuleSlot(AppState& state, int slotIndex);
    bool CommitChordEdit(AppState& state, size_t rowIndex, const HotkeyChord& newChord);
    bool CommitEnumEdit(AppState& state, size_t rowIndex, int newValue);
    bool CommitBoolEdit(AppState& state, size_t rowIndex, bool newValue);
    void StartHotkeyCapture(AppState& state, size_t rowIndex);
}
