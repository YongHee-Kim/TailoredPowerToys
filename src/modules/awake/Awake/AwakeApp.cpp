#include "pch.h"
#include "AwakeApp.h"

#include <common/interop/shared_constants.h>
#include <common/logger/logger.h>
#include <common/utils/winapi_error.h>

namespace
{
    constexpr const wchar_t* kWindowClassName = L"Awake.MessageWindow";
    constexpr const wchar_t* kWindowTitle = L"PowerToys Awake";

    constexpr UINT kTrayIconId = 1;
    constexpr UINT WM_APP_TRAY_CALLBACK = WM_APP + 1;
    constexpr UINT WM_APP_SETTINGS_FILE_CHANGED = WM_APP + 2;
    constexpr UINT WM_APP_EXIT_REQUESTED = WM_APP + 3;

    constexpr UINT_PTR TIMER_ID_TICK = 1;
    constexpr UINT_PTR TIMER_ID_SETTINGS_DEBOUNCE = 2;
    constexpr UINT kTickIntervalMs = 1000;
    constexpr UINT kSettingsDebounceMs = 150;

    constexpr UINT IDM_MODE_PASSIVE = 1001;
    constexpr UINT IDM_MODE_INDEFINITE = 1002;
    constexpr UINT IDM_MODE_EXPIRABLE_DISPLAY = 1003;
    constexpr UINT IDM_KEEP_DISPLAY_ON = 1004;
    constexpr UINT IDM_ALLOW_DISPLAY_OFF_LOCKED = 1005;
    constexpr UINT IDM_EDIT_SETTINGS = 1006;
    constexpr UINT IDM_EXIT = 1007;
    constexpr UINT IDM_TRAY_TIME_BASE = 2000;

    const wchar_t* IconFileForMode(AwakeLogic::AwakeMode mode) noexcept
    {
        switch (mode)
        {
        case AwakeLogic::AwakeMode::PASSIVE:
            return L"disabled.ico";
        case AwakeLogic::AwakeMode::INDEFINITE:
            return L"indefinite.ico";
        case AwakeLogic::AwakeMode::TIMED:
            return L"timed.ico";
        case AwakeLogic::AwakeMode::EXPIRABLE:
            return L"expirable.ico";
        default:
            return L"Awake.ico";
        }
    }

    void AppendTextItem(HMENU menu, UINT id, const std::wstring& text, bool checked, bool enabled)
    {
        UINT flags = MF_STRING;
        if (checked)
        {
            flags |= MF_CHECKED;
        }
        if (!enabled)
        {
            flags |= MF_GRAYED | MF_DISABLED;
        }
        AppendMenuW(menu, flags, id, text.c_str());
    }
}

AwakeApp::AwakeApp(HINSTANCE hInstance, AwakeLogic::AwakeCliOptions cliOptions, std::wstring exeDir) :
    m_hInstance(hInstance),
    m_cli(std::move(cliOptions)),
    m_exeDir(std::move(exeDir)),
    m_taskbarCreatedMsg(RegisterWindowMessageW(L"TaskbarCreated"))
{
}

AwakeApp::~AwakeApp()
{
    Shutdown();
}

int AwakeApp::Run()
{
    m_exitEvent.reset(CreateEventW(nullptr, TRUE, FALSE, CommonSharedConstants::AWAKE_EXIT_EVENT));
    if (!m_exitEvent)
    {
        Logger::error(L"Failed to open/create Awake exit event: {}", get_last_error_or_default(GetLastError()));
        return 1;
    }

    if (WaitForSingleObject(m_exitEvent.get(), 0) == WAIT_OBJECT_0)
    {
        Logger::info("Awake exit event is already signaled; exiting cleanly.");
        return 0;
    }

    if (m_cli.pid > 0)
    {
        m_parentProcess.reset(OpenProcess(SYNCHRONIZE, FALSE, m_cli.pid));
        if (!m_parentProcess)
        {
            Logger::warn(L"Parent process PID {} cannot be opened ({}); exiting cleanly.", m_cli.pid, get_last_error_or_default(GetLastError()));
            return 0;
        }
        if (WaitForSingleObject(m_parentProcess.get(), 0) != WAIT_TIMEOUT)
        {
            Logger::info(L"Parent process PID {} has already exited; exiting cleanly.", m_cli.pid);
            return 0;
        }
    }

    m_monitorStopEvent.create(wil::EventOptions::ManualReset);

    if (!CreateMessageWindow())
    {
        return 1;
    }

    m_powerWorker.Start();

    if (m_cli.usePtConfig)
    {
        m_settingsStore.EnsureExists();
        const HWND targetHwnd = m_hwnd;
        m_settingsStore.StartWatching([targetHwnd]() {
            PostMessageW(targetHwnd, WM_APP_SETTINGS_FILE_CHANGED, 0, 0);
        });
    }

    ApplyInitialState();
    UpdateTrayIcon(true);
    StartMonitorThread();

    MSG msg = {};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    Shutdown();
    return 0;
}

bool AwakeApp::CreateMessageWindow()
{
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &AwakeApp::WindowProc;
    wc.hInstance = m_hInstance;
    wc.lpszClassName = kWindowClassName;

    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
    {
        Logger::error(L"Failed to register window class '{}': {}", kWindowClassName, get_last_error_or_default(GetLastError()));
        return false;
    }

    // Use a regular hidden top-level window (not HWND_MESSAGE) so we receive WM_POWERBROADCAST and TaskbarCreated.
    m_hwnd = CreateWindowExW(
        0,
        kWindowClassName,
        kWindowTitle,
        WS_OVERLAPPED,
        0,
        0,
        0,
        0,
        nullptr,
        nullptr,
        m_hInstance,
        this);
    if (m_hwnd == nullptr)
    {
        Logger::error(L"Failed to create message window: {}", get_last_error_or_default(GetLastError()));
        return false;
    }

    if (WTSRegisterSessionNotification(m_hwnd, NOTIFY_FOR_THIS_SESSION))
    {
        m_wtsRegistered = true;
    }
    else
    {
        Logger::warn(L"WTSRegisterSessionNotification failed: {}", get_last_error_or_default(GetLastError()));
    }

    return true;
}

void AwakeApp::StartMonitorThread()
{
    if (!m_exitEvent || !m_monitorStopEvent)
    {
        return;
    }

    const HWND targetHwnd = m_hwnd;
    const HANDLE stopHandle = m_monitorStopEvent.get();
    const HANDLE exitHandle = m_exitEvent.get();
    const HANDLE parentHandle = m_parentProcess.get();

    m_monitorThread = std::thread([targetHwnd, stopHandle, exitHandle, parentHandle]() {
        HANDLE handles[3] = { stopHandle, exitHandle, parentHandle };
        const DWORD count = (parentHandle != nullptr) ? 3U : 2U;
        const DWORD result = WaitForMultipleObjects(count, handles, FALSE, INFINITE);
        if (result == WAIT_OBJECT_0 + 1 || result == WAIT_OBJECT_0 + 2)
        {
            PostMessageW(targetHwnd, WM_APP_EXIT_REQUESTED, 0, 0);
        }
    });
}

void AwakeApp::StopMonitorThread() noexcept
{
    if (m_monitorStopEvent)
    {
        m_monitorStopEvent.SetEvent();
    }
    if (m_monitorThread.joinable())
    {
        m_monitorThread.join();
    }
}

void AwakeApp::ApplyInitialState()
{
    if (m_cli.usePtConfig)
    {
        Logger::info("Starting Awake in --use-pt-config mode.");
        ApplySettings(m_settingsStore.Load(), false);
        return;
    }

    AwakeLogic::AwakeSettings initial;
    initial.keepDisplayOn = m_cli.displayOn;

    if (!m_cli.expireAt.empty())
    {
        initial.mode = AwakeLogic::AwakeMode::EXPIRABLE;
        initial.expirationDateTime = m_cli.expireAt;
        Logger::info(L"Starting Awake in CLI EXPIRABLE mode until {}.", m_cli.expireAt);
    }
    else if (m_cli.timeLimitSeconds > 0)
    {
        initial.mode = AwakeLogic::AwakeMode::TIMED;
        initial.intervalHours = m_cli.timeLimitSeconds / 3600U;
        initial.intervalMinutes = (m_cli.timeLimitSeconds % 3600U) / 60U;
        m_settings = initial;
        m_activeTimedSeconds = m_cli.timeLimitSeconds;
        m_timedDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(m_cli.timeLimitSeconds);
        m_expirationUnixSeconds.reset();
        StartTickTimer();
        ApplyPowerState();
        Logger::info(L"Starting Awake in CLI TIMED mode for {} seconds.", m_cli.timeLimitSeconds);
        return;
    }
    else
    {
        initial.mode = AwakeLogic::AwakeMode::INDEFINITE;
        Logger::info(L"Starting Awake in CLI INDEFINITE mode (displayOn={}).", m_cli.displayOn);
    }

    ApplySettings(initial, false);
}

void AwakeApp::ApplySettings(const AwakeLogic::AwakeSettings& newSettings, bool fromExternalReload)
{
    const bool wasTimed = (m_settings.mode == AwakeLogic::AwakeMode::TIMED);
    const bool timedIntervalUnchanged =
        wasTimed &&
        m_settings.intervalHours == newSettings.intervalHours &&
        m_settings.intervalMinutes == newSettings.intervalMinutes &&
        m_timedDeadline.has_value();

    m_settings = newSettings;

    switch (m_settings.mode)
    {
    case AwakeLogic::AwakeMode::TIMED:
    {
        if (!fromExternalReload || !timedIntervalUnchanged)
        {
            const uint32_t totalSeconds = AwakeLogic::ComputeTimedSeconds(m_settings.intervalHours, m_settings.intervalMinutes);
            if (totalSeconds == 0)
            {
                m_settings.mode = AwakeLogic::AwakeMode::PASSIVE;
                m_timedDeadline.reset();
                m_expirationUnixSeconds.reset();
                m_activeTimedSeconds = 0;
                StopTickTimer();
            }
            else
            {
                m_activeTimedSeconds = totalSeconds;
                m_timedDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(totalSeconds);
                m_expirationUnixSeconds.reset();
                StartTickTimer();
            }
        }
        break;
    }
    case AwakeLogic::AwakeMode::EXPIRABLE:
    {
        m_timedDeadline.reset();
        m_activeTimedSeconds = 0;
        const auto parsed = AwakeLogic::ParseIso8601ToUnixSeconds(m_settings.expirationDateTime);
        if (parsed.has_value() && AwakeLogic::ComputeRemainingSeconds(*parsed, AwakeLogic::GetCurrentUnixSeconds()) > 0)
        {
            m_expirationUnixSeconds = *parsed;
            StartTickTimer();
        }
        else
        {
            Logger::info("Configured expiration timestamp is invalid or already elapsed; switching to PASSIVE.");
            m_settings.mode = AwakeLogic::AwakeMode::PASSIVE;
            m_expirationUnixSeconds.reset();
            StopTickTimer();
        }
        break;
    }
    case AwakeLogic::AwakeMode::PASSIVE:
    case AwakeLogic::AwakeMode::INDEFINITE:
    default:
        m_timedDeadline.reset();
        m_expirationUnixSeconds.reset();
        m_activeTimedSeconds = 0;
        StopTickTimer();
        break;
    }

    ApplyPowerState();
    UpdateTrayIcon(false);
}

void AwakeApp::ApplyPowerState()
{
    const EXECUTION_STATE state = AwakeLogic::ComputeAwakeState(
        m_settings.mode,
        m_settings.keepDisplayOn,
        m_isScreenLocked,
        m_settings.allowDisplayOffWhileLocked);
    m_powerWorker.PostState(state);
}

void AwakeApp::CheckExpirationAndTick()
{
    if (m_settings.mode == AwakeLogic::AwakeMode::TIMED || m_settings.mode == AwakeLogic::AwakeMode::EXPIRABLE)
    {
        if (ComputeCurrentRemainingSeconds() <= 0)
        {
            Logger::info("Awake timer/expiration reached; transitioning to PASSIVE.");
            TransitionToPassive(true);
            return;
        }
        UpdateTrayIcon(false);
    }
    else
    {
        StopTickTimer();
    }
}

void AwakeApp::StartTickTimer()
{
    if (m_hwnd != nullptr && !m_tickTimerActive)
    {
        if (SetTimer(m_hwnd, TIMER_ID_TICK, kTickIntervalMs, nullptr) != 0)
        {
            m_tickTimerActive = true;
        }
    }
}

void AwakeApp::StopTickTimer()
{
    if (m_hwnd != nullptr && m_tickTimerActive)
    {
        KillTimer(m_hwnd, TIMER_ID_TICK);
        m_tickTimerActive = false;
    }
}

void AwakeApp::TransitionToPassive(bool persistIfConfigMode)
{
    m_settings.mode = AwakeLogic::AwakeMode::PASSIVE;
    m_timedDeadline.reset();
    m_expirationUnixSeconds.reset();
    m_activeTimedSeconds = 0;
    StopTickTimer();
    ApplyPowerState();
    UpdateTrayIcon(false);
    if (persistIfConfigMode)
    {
        PersistIfConfigMode();
    }
}

int64_t AwakeApp::ComputeCurrentRemainingSeconds() const noexcept
{
    if (m_settings.mode == AwakeLogic::AwakeMode::TIMED && m_timedDeadline.has_value())
    {
        const auto now = std::chrono::steady_clock::now();
        if (*m_timedDeadline <= now)
        {
            return 0;
        }
        const auto diff = std::chrono::duration_cast<std::chrono::seconds>(*m_timedDeadline - now + std::chrono::milliseconds(999));
        return diff.count();
    }
    if (m_settings.mode == AwakeLogic::AwakeMode::EXPIRABLE && m_expirationUnixSeconds.has_value())
    {
        return AwakeLogic::ComputeRemainingSeconds(*m_expirationUnixSeconds, AwakeLogic::GetCurrentUnixSeconds());
    }
    return 0;
}

void AwakeApp::LoadIconForMode(AwakeLogic::AwakeMode mode)
{
    const wchar_t* targetName = IconFileForMode(mode);
    if (m_currentIcon != nullptr && m_currentIconFile == targetName)
    {
        return;
    }

    const int cx = GetSystemMetrics(SM_CXSMICON);
    const int cy = GetSystemMetrics(SM_CYSMICON);
    const std::filesystem::path assetsDir = std::filesystem::path(m_exeDir) / L"Assets" / L"Awake";
    const std::filesystem::path primaryPath = assetsDir / targetName;
    const std::filesystem::path fallbackPath = assetsDir / L"Awake.ico";

    HICON newIcon = static_cast<HICON>(LoadImageW(nullptr, primaryPath.c_str(), IMAGE_ICON, cx, cy, LR_LOADFROMFILE));
    bool ownsNew = (newIcon != nullptr);
    if (newIcon == nullptr)
    {
        newIcon = static_cast<HICON>(LoadImageW(nullptr, fallbackPath.c_str(), IMAGE_ICON, cx, cy, LR_LOADFROMFILE));
        ownsNew = (newIcon != nullptr);
    }
    if (newIcon == nullptr)
    {
        newIcon = LoadIconW(nullptr, IDI_APPLICATION);
        ownsNew = false;
    }

    if (m_ownsIcon && m_currentIcon != nullptr)
    {
        DestroyIcon(m_currentIcon);
    }
    m_currentIcon = newIcon;
    m_ownsIcon = ownsNew;
    m_currentIconFile = targetName;
}

std::wstring AwakeApp::BuildTooltipText() const
{
    switch (m_settings.mode)
    {
    case AwakeLogic::AwakeMode::PASSIVE:
        return L"PowerToys Awake - Off (Passive)";
    case AwakeLogic::AwakeMode::INDEFINITE:
        return m_settings.keepDisplayOn
            ? L"PowerToys Awake - Indefinite (Display on)"
            : L"PowerToys Awake - Indefinite (System only)";
    case AwakeLogic::AwakeMode::TIMED:
        return std::format(L"PowerToys Awake - Timed ({})", AwakeLogic::FormatRemainingDuration(ComputeCurrentRemainingSeconds()));
    case AwakeLogic::AwakeMode::EXPIRABLE:
        return std::format(L"PowerToys Awake - Until expiration ({})", AwakeLogic::FormatRemainingDuration(ComputeCurrentRemainingSeconds()));
    default:
        return L"PowerToys Awake";
    }
}

void AwakeApp::UpdateTrayIcon(bool forceAdd)
{
    if (m_hwnd == nullptr)
    {
        return;
    }

    const std::wstring previousIconFile = m_currentIconFile;
    LoadIconForMode(m_settings.mode);
    const std::wstring tooltip = BuildTooltipText();

    if (!forceAdd && m_trayIconAdded && previousIconFile == m_currentIconFile && m_lastTooltip == tooltip)
    {
        return;
    }

    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd = m_hwnd;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = WM_APP_TRAY_CALLBACK;
    nid.hIcon = m_currentIcon;
    wcsncpy_s(nid.szTip, tooltip.c_str(), _TRUNCATE);

    if (forceAdd || !m_trayIconAdded)
    {
        if (Shell_NotifyIconW(NIM_ADD, &nid))
        {
            m_trayIconAdded = true;
            m_lastTooltip = tooltip;
        }
        else if (Shell_NotifyIconW(NIM_MODIFY, &nid))
        {
            m_trayIconAdded = true;
            m_lastTooltip = tooltip;
        }
    }
    else
    {
        if (Shell_NotifyIconW(NIM_MODIFY, &nid))
        {
            m_lastTooltip = tooltip;
        }
    }
}

void AwakeApp::RemoveTrayIcon() noexcept
{
    if (m_trayIconAdded && m_hwnd != nullptr)
    {
        NOTIFYICONDATAW nid = {};
        nid.cbSize = sizeof(nid);
        nid.hWnd = m_hwnd;
        nid.uID = kTrayIconId;
        Shell_NotifyIconW(NIM_DELETE, &nid);
        m_trayIconAdded = false;
    }

    if (m_ownsIcon && m_currentIcon != nullptr)
    {
        DestroyIcon(m_currentIcon);
    }
    m_currentIcon = nullptr;
    m_ownsIcon = false;
    m_currentIconFile.clear();
}

void AwakeApp::ShowContextMenu()
{
    if (m_menuOpen || m_hwnd == nullptr)
    {
        return;
    }

    wil::unique_hmenu menu(CreatePopupMenu());
    wil::unique_hmenu timedMenu(CreatePopupMenu());
    if (!menu || !timedMenu)
    {
        return;
    }

    const bool isPassive = (m_settings.mode == AwakeLogic::AwakeMode::PASSIVE);
    const bool isIndefinite = (m_settings.mode == AwakeLogic::AwakeMode::INDEFINITE);
    const bool isTimed = (m_settings.mode == AwakeLogic::AwakeMode::TIMED);
    const bool isExpirable = (m_settings.mode == AwakeLogic::AwakeMode::EXPIRABLE);

    AppendTextItem(menu.get(), IDM_MODE_PASSIVE, L"Off (Passive)", isPassive, true);
    AppendTextItem(menu.get(), IDM_MODE_INDEFINITE, L"Keep awake indefinitely", isIndefinite, true);

    m_menuTrayDurations.clear();
    const auto trayTimes = AwakeLogic::GetEffectiveTrayTimes(m_settings);
    for (size_t i = 0; i < trayTimes.size(); ++i)
    {
        const auto& [label, seconds] = trayTimes[i];
        m_menuTrayDurations.push_back(seconds);
        const UINT cmdId = IDM_TRAY_TIME_BASE + static_cast<UINT>(i);
        AppendTextItem(timedMenu.get(), cmdId, label, isTimed && m_activeTimedSeconds == seconds, true);
    }

    MENUITEMINFOW submenuItem = {};
    submenuItem.cbSize = sizeof(submenuItem);
    submenuItem.fMask = MIIM_STRING | MIIM_SUBMENU | MIIM_STATE;
    std::wstring timedText = L"Keep awake temporarily";
    submenuItem.dwTypeData = timedText.data();
    submenuItem.hSubMenu = timedMenu.get();
    submenuItem.fState = isTimed ? MFS_CHECKED : MFS_UNCHECKED;
    if (InsertMenuItemW(menu.get(), GetMenuItemCount(menu.get()), TRUE, &submenuItem))
    {
        // Ownership transferred to parent menu.
        timedMenu.release();
    }

    const std::wstring expirableText = isExpirable && !m_settings.expirationDateTime.empty()
        ? std::format(L"Keep awake until expiration ({})", m_settings.expirationDateTime)
        : L"Keep awake until expiration";
    AppendTextItem(menu.get(), IDM_MODE_EXPIRABLE_DISPLAY, expirableText, isExpirable, false);

    AppendMenuW(menu.get(), MF_SEPARATOR, 0, nullptr);

    AppendTextItem(menu.get(), IDM_KEEP_DISPLAY_ON, L"Keep screen on", m_settings.keepDisplayOn, !isPassive);
    AppendTextItem(
        menu.get(),
        IDM_ALLOW_DISPLAY_OFF_LOCKED,
        L"Allow display off when locked",
        m_settings.allowDisplayOffWhileLocked,
        !isPassive && m_settings.keepDisplayOn);

    AppendMenuW(menu.get(), MF_SEPARATOR, 0, nullptr);

    AppendTextItem(menu.get(), IDM_EDIT_SETTINGS, L"Edit settings.json", false, true);
    AppendTextItem(menu.get(), IDM_EXIT, L"Exit", false, true);

    POINT pt = {};
    GetCursorPos(&pt);

    m_menuOpen = true;
    SetForegroundWindow(m_hwnd);
    const BOOL selected = TrackPopupMenuEx(
        menu.get(),
        TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
        pt.x,
        pt.y,
        m_hwnd,
        nullptr);
    PostMessageW(m_hwnd, WM_NULL, 0, 0);
    m_menuOpen = false;

    if (m_exitPending)
    {
        DestroyWindow(m_hwnd);
        return;
    }

    if (selected != 0)
    {
        ExecuteMenuCommand(static_cast<UINT>(selected));
    }
}

void AwakeApp::ExecuteMenuCommand(UINT commandId)
{
    if (commandId == IDM_MODE_PASSIVE)
    {
        TransitionToPassive(true);
        return;
    }

    if (commandId == IDM_MODE_INDEFINITE)
    {
        m_settings.mode = AwakeLogic::AwakeMode::INDEFINITE;
        m_timedDeadline.reset();
        m_expirationUnixSeconds.reset();
        m_activeTimedSeconds = 0;
        StopTickTimer();
        ApplyPowerState();
        UpdateTrayIcon(false);
        PersistIfConfigMode();
        return;
    }

    if (commandId >= IDM_TRAY_TIME_BASE && commandId < IDM_TRAY_TIME_BASE + m_menuTrayDurations.size())
    {
        const uint32_t seconds = m_menuTrayDurations[commandId - IDM_TRAY_TIME_BASE];
        if (seconds > 0)
        {
            m_settings.mode = AwakeLogic::AwakeMode::TIMED;
            m_settings.intervalHours = seconds / 3600U;
            m_settings.intervalMinutes = (seconds % 3600U) / 60U;
            m_activeTimedSeconds = seconds;
            m_timedDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
            m_expirationUnixSeconds.reset();
            StartTickTimer();
            ApplyPowerState();
            UpdateTrayIcon(false);
            PersistIfConfigMode();
        }
        return;
    }

    if (commandId == IDM_KEEP_DISPLAY_ON)
    {
        if (m_settings.mode != AwakeLogic::AwakeMode::PASSIVE)
        {
            m_settings.keepDisplayOn = !m_settings.keepDisplayOn;
            ApplyPowerState();
            UpdateTrayIcon(false);
            PersistIfConfigMode();
        }
        return;
    }

    if (commandId == IDM_ALLOW_DISPLAY_OFF_LOCKED)
    {
        if (m_settings.mode != AwakeLogic::AwakeMode::PASSIVE && m_settings.keepDisplayOn)
        {
            m_settings.allowDisplayOffWhileLocked = !m_settings.allowDisplayOffWhileLocked;
            ApplyPowerState();
            UpdateTrayIcon(false);
            PersistIfConfigMode();
        }
        return;
    }

    if (commandId == IDM_EDIT_SETTINGS)
    {
        m_settingsStore.EnsureExists();
        const INT_PTR result = reinterpret_cast<INT_PTR>(ShellExecuteW(
            m_hwnd,
            L"open",
            m_settingsStore.Path().c_str(),
            nullptr,
            nullptr,
            SW_SHOWNORMAL));
        if (result <= 32)
        {
            Logger::warn(L"Failed to open settings file '{}': ShellExecute returned {}.", m_settingsStore.Path(), result);
        }
        return;
    }

    if (commandId == IDM_EXIT)
    {
        PostMessageW(m_hwnd, WM_APP_EXIT_REQUESTED, 0, 0);
    }
}

void AwakeApp::PersistIfConfigMode()
{
    if (m_cli.usePtConfig)
    {
        m_settingsStore.Save(m_settings);
    }
}

LRESULT CALLBACK AwakeApp::WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_NCCREATE)
    {
        const auto* createStruct = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        auto* self = static_cast<AwakeApp*>(createStruct->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        if (self != nullptr)
        {
            self->m_hwnd = hwnd;
        }
    }

    auto* self = reinterpret_cast<AwakeApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self != nullptr)
    {
        return self->HandleMessage(hwnd, msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT AwakeApp::HandleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (m_taskbarCreatedMsg != 0 && msg == m_taskbarCreatedMsg)
    {
        UpdateTrayIcon(true);
        return 0;
    }

    switch (msg)
    {
    case WM_APP_TRAY_CALLBACK:
    {
        const UINT eventMsg = LOWORD(static_cast<DWORD_PTR>(lParam));
        if (eventMsg == WM_RBUTTONUP || eventMsg == WM_CONTEXTMENU)
        {
            ShowContextMenu();
        }
        return 0;
    }
    case WM_APP_SETTINGS_FILE_CHANGED:
        SetTimer(hwnd, TIMER_ID_SETTINGS_DEBOUNCE, kSettingsDebounceMs, nullptr);
        return 0;
    case WM_TIMER:
        if (wParam == TIMER_ID_TICK)
        {
            CheckExpirationAndTick();
            return 0;
        }
        if (wParam == TIMER_ID_SETTINGS_DEBOUNCE)
        {
            KillTimer(hwnd, TIMER_ID_SETTINGS_DEBOUNCE);
            if (m_cli.usePtConfig)
            {
                Logger::info("Reloading Awake settings.json after external modification.");
                ApplySettings(m_settingsStore.Load(), true);
            }
            return 0;
        }
        break;
    case WM_WTSSESSION_CHANGE:
        if (wParam == WTS_SESSION_LOCK)
        {
            m_isScreenLocked = true;
            ApplyPowerState();
        }
        else if (wParam == WTS_SESSION_UNLOCK)
        {
            m_isScreenLocked = false;
            ApplyPowerState();
        }
        return 0;
    case WM_POWERBROADCAST:
        if (wParam == PBT_APMRESUMEAUTOMATIC || wParam == PBT_APMPOWERSTATUSCHANGE)
        {
            CheckExpirationAndTick();
            ApplyPowerState();
        }
        return TRUE;
    case WM_APP_EXIT_REQUESTED:
    case WM_CLOSE:
        if (m_menuOpen)
        {
            m_exitPending = true;
            EndMenu();
        }
        else
        {
            DestroyWindow(hwnd);
        }
        return 0;
    case WM_DESTROY:
        if (m_wtsRegistered)
        {
            WTSUnRegisterSessionNotification(hwnd);
            m_wtsRegistered = false;
        }
        StopTickTimer();
        KillTimer(hwnd, TIMER_ID_SETTINGS_DEBOUNCE);
        RemoveTrayIcon();
        m_hwnd = nullptr;
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void AwakeApp::Shutdown() noexcept
{
    if (m_shutdownDone)
    {
        return;
    }
    m_shutdownDone = true;

    m_settingsStore.StopWatching();
    StopMonitorThread();
    StopTickTimer();
    if (m_hwnd != nullptr)
    {
        KillTimer(m_hwnd, TIMER_ID_SETTINGS_DEBOUNCE);
        if (m_wtsRegistered)
        {
            WTSUnRegisterSessionNotification(m_hwnd);
            m_wtsRegistered = false;
        }
        RemoveTrayIcon();
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
    else
    {
        RemoveTrayIcon();
    }
    m_powerWorker.Stop();
}
