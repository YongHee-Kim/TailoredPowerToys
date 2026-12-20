#pragma once

#include "AwakeLogic.h"
#include "PowerStateWorker.h"
#include "SettingsStore.h"

#include <wil/resource.h>

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <thread>
#include <vector>

class AwakeApp
{
public:
    AwakeApp(HINSTANCE hInstance, AwakeLogic::AwakeCliOptions cliOptions, std::wstring exeDir);
    ~AwakeApp();

    AwakeApp(const AwakeApp&) = delete;
    AwakeApp& operator=(const AwakeApp&) = delete;
    AwakeApp(AwakeApp&&) = delete;
    AwakeApp& operator=(AwakeApp&&) = delete;

    int Run();

private:
    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    bool CreateMessageWindow();
    void StartMonitorThread();
    void StopMonitorThread() noexcept;
    void ApplyInitialState();
    void ApplySettings(const AwakeLogic::AwakeSettings& newSettings, bool fromExternalReload);
    void ApplyPowerState();
    void CheckExpirationAndTick();
    void StartTickTimer();
    void StopTickTimer();
    void TransitionToPassive(bool persistIfConfigMode);

    void UpdateTrayIcon(bool forceAdd);
    void RemoveTrayIcon() noexcept;
    void LoadIconForMode(AwakeLogic::AwakeMode mode);
    std::wstring BuildTooltipText() const;
    int64_t ComputeCurrentRemainingSeconds() const noexcept;

    void ShowContextMenu();
    void ExecuteMenuCommand(UINT commandId);
    void PersistIfConfigMode();

    void Shutdown() noexcept;

    HINSTANCE m_hInstance = nullptr;
    AwakeLogic::AwakeCliOptions m_cli;
    std::wstring m_exeDir;
    AwakeLogic::AwakeSettings m_settings;

    bool m_isScreenLocked = false;
    std::optional<std::chrono::steady_clock::time_point> m_timedDeadline;
    std::optional<int64_t> m_expirationUnixSeconds;
    uint32_t m_activeTimedSeconds = 0;

    HWND m_hwnd = nullptr;
    UINT m_taskbarCreatedMsg = 0;
    bool m_wtsRegistered = false;
    bool m_trayIconAdded = false;
    HICON m_currentIcon = nullptr;
    bool m_ownsIcon = false;
    std::wstring m_currentIconFile;
    std::wstring m_lastTooltip;
    bool m_menuOpen = false;
    bool m_exitPending = false;
    bool m_tickTimerActive = false;
    bool m_shutdownDone = false;

    std::vector<uint32_t> m_menuTrayDurations;

    PowerStateWorker m_powerWorker;
    SettingsStore m_settingsStore;

    wil::unique_handle m_exitEvent;
    wil::unique_handle m_parentProcess;
    wil::unique_event m_monitorStopEvent;
    std::thread m_monitorThread;
};
