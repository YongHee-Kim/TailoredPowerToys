#include "pch.h"

#include "App.h"

#include "Constants.h"
#include "ImageCodec.h"
#include "InputInjection.h"
#include "PairingDialog.h"
#include "ShortcutSync.h"
#include "resource.h"

#include <common/logger/logger.h>
#include <common/SettingsAPI/FileWatcher.h>
#include <common/SettingsAPI/settings_helpers.h>

namespace mwbrt
{
    namespace
    {
        constexpr UINT WM_APP_INVOKE = WM_APP + 20; // lParam = std::function<void()>* (owned by receiver)

        std::wstring LocalMachineName()
        {
            wchar_t buf[MAX_COMPUTERNAME_LENGTH + 64]{};
            DWORD size = static_cast<DWORD>(std::size(buf));
            if (GetComputerNameExW(ComputerNamePhysicalNetBIOS, buf, &size) && size != 0)
            {
                return std::wstring(buf, size);
            }
            std::array<uint8_t, 4> r{};
            mwb::RandomBytes(r);
            return L"RANDOM" + std::to_wstring(mwb::ReadU32Le(r.data()) % 100000);
        }

        std::wstring ExePath()
        {
            std::wstring path(MAX_PATH, L'\0');
            for (;;)
            {
                const DWORD n = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
                if (n == 0)
                {
                    return {};
                }
                if (n < path.size())
                {
                    path.resize(n);
                    return path;
                }
                path.resize(path.size() * 2);
            }
        }

        bool ForegroundIsBlockingFullscreen(const std::vector<std::wstring>& excluded)
        {
            const HWND fg = GetForegroundWindow();
            if (fg == nullptr || fg == GetShellWindow() || fg == GetDesktopWindow())
            {
                return false;
            }
            // A window with a caption (e.g. maximized with an auto-hide taskbar) is not fullscreen.
            if ((GetWindowLongW(fg, GWL_STYLE) & WS_CAPTION) == WS_CAPTION)
            {
                return false;
            }
            wchar_t cls[64]{};
            GetClassNameW(fg, cls, static_cast<int>(std::size(cls)));
            if (wcscmp(cls, L"Progman") == 0 || wcscmp(cls, L"WorkerW") == 0)
            {
                return false;
            }
            RECT wr{};
            if (!GetWindowRect(fg, &wr))
            {
                return false;
            }
            MONITORINFO mi{};
            mi.cbSize = sizeof(mi);
            if (!GetMonitorInfoW(MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST), &mi))
            {
                return false;
            }
            const bool covers = wr.left <= mi.rcMonitor.left && wr.top <= mi.rcMonitor.top && wr.right >= mi.rcMonitor.right && wr.bottom >= mi.rcMonitor.bottom;
            if (!covers)
            {
                return false;
            }
            DWORD pid = 0;
            GetWindowThreadProcessId(fg, &pid);
            wil::unique_handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
            if (process)
            {
                std::wstring image(MAX_PATH * 2, L'\0');
                DWORD size = static_cast<DWORD>(image.size());
                if (QueryFullProcessImageNameW(process.get(), 0, image.data(), &size))
                {
                    image.resize(size);
                    const auto name = std::filesystem::path(image).filename().wstring();
                    if (IsExcludedApp(name, excluded))
                    {
                        return false;
                    }
                }
            }
            return true;
        }

        mwb::Packet MakePacket(mwb::PackageType type, uint32_t des)
        {
            mwb::Packet p(type);
            p.SetDes(des);
            return p;
        }
    }

    App& App::Instance()
    {
        // Intentionally leaked: detached worker threads may still reference it while the process exits.
        static App* instance = new App();
        return *instance;
    }

    App::App() :
        m_net(*this), m_clipboard(*this)
    {
    }

    void App::EmergencyRestore() noexcept
    {
        InputHooks::EmergencyUnhook();
        ClipCursor(nullptr);
        auto& app = Instance();
        if (auto snap = app.m_snapshot.load())
        {
            app.m_desId.store(snap->localId);
        }
    }

    // ---------------------------------------------------------------------------------------------
    // Lifecycle
    // ---------------------------------------------------------------------------------------------

    int App::Run(HINSTANCE instance, DWORD runnerPid)
    {
        m_instance = instance;
        m_runnerPid = runnerPid;

        mwb::WinsockInit winsock;
        if (!winsock.Ok())
        {
            Logger::error("MWB: WSAStartup failed");
            return 1;
        }

        if (!LoadInitialState() || !CreateMainWindow())
        {
            return 1;
        }

        // Exit signals: module exit event and Runner process.
        wil::unique_event_nothrow stopWatcher(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        wil::unique_event_nothrow exitEvent;
        wil::unique_handle runner;
        if (runnerPid != 0)
        {
            const std::wstring eventName = std::wstring(kExitEventPrefix) + std::to_wstring(runnerPid);
            exitEvent.reset(CreateEventW(nullptr, TRUE, FALSE, eventName.c_str()));
            runner.reset(OpenProcess(SYNCHRONIZE, FALSE, runnerPid));
            if (!runner)
            {
                Logger::warn("MWB: cannot open runner process {}: {}", runnerPid, GetLastError());
                if (GetLastError() == ERROR_INVALID_PARAMETER)
                {
                    DestroyWindow(m_hwnd);
                    Shutdown();
                    return 0;
                }
            }
        }
        std::vector<HANDLE> handles{ stopWatcher.get() };
        if (exitEvent)
        {
            handles.push_back(exitEvent.get());
        }
        if (runner)
        {
            handles.push_back(runner.get());
        }
        const HWND hwnd = m_hwnd;
        std::thread watcher([handles, hwnd]() {
            const DWORD r = WaitForMultipleObjects(static_cast<DWORD>(handles.size()), handles.data(), FALSE, INFINITE);
            if (r != WAIT_OBJECT_0 && r < WAIT_OBJECT_0 + handles.size())
            {
                Logger::info("MWB: exit requested (event/runner)");
                PostMessageW(hwnd, WM_CLOSE, 0, 0);
            }
        });

        // Settings file watcher (debounced on the UI thread).
        std::unique_ptr<FileWatcher> settingsWatcher;
        try
        {
            settingsWatcher = std::make_unique<FileWatcher>(m_settingsPath, [hwnd]() { PostMessageW(hwnd, WM_APP_SETTINGS_CHANGED, 0, 0); });
        }
        catch (...)
        {
            Logger::warn("MWB: settings watcher failed to start");
        }

        EvaluateSession();
        ComputeMagicAndRestart();

        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0)
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        settingsWatcher.reset();
        SetEvent(stopWatcher.get());
        if (watcher.joinable())
        {
            watcher.join();
        }
        Shutdown();
        return 0;
    }

    bool App::LoadInitialState()
    {
        m_settingsPath = mwb::SettingsStore::DefaultPath();
        auto store = mwb::SettingsStore::LoadFromFile(m_settingsPath);
        bool dirty = store.migratedFromLegacy;

        m_localName = LocalMachineName();
        if (store.settings.useService)
        {
            Logger::warn("MWB: UseService=true is ignored (service mode is deferred in this build)");
            m_loggedUseService = true;
        }

        // Pairing key (§11, Passthrough codec).
        const auto resolved = mwb::ResolveStoredKey(store.settings.securityKey);
        switch (resolved.status)
        {
        case mwb::StoredKeyStatus::Generated:
            store.settings.securityKey = resolved.storedValue;
            m_key = resolved.key;
            m_generatedKey = true;
            dirty = true;
            Logger::info("MWB: generated a new pairing key");
            break;
        case mwb::StoredKeyStatus::Ok:
            m_key = resolved.key;
            break;
        case mwb::StoredKeyStatus::ModeMismatch:
            m_keyStatus = L"Pairing key must be re-entered";
            Logger::warn("MWB: stored pairing key is a DPAPI blob (service mode); it must be re-entered");
            break;
        case mwb::StoredKeyStatus::Invalid:
        default:
            m_keyStatus = std::wstring(mwb::KeyValidationError);
            Logger::warn("MWB: stored pairing key is invalid; staying disconnected until a valid key is set");
            break;
        }

        // Machine identity.
        if (store.settings.machineId <= 0 || store.settings.machineId > INT32_MAX || !mwb::IsValidMachineId(static_cast<uint32_t>(store.settings.machineId)))
        {
            store.settings.machineId = mwb::GenerateMachineId();
            dirty = true;
        }
        m_localId = static_cast<uint32_t>(store.settings.machineId);

        // Matrix: ensure the local name is present (upstream behaviour).
        m_matrix = MatrixFromSettings(store.settings);
        if (EnsureInMatrix(m_matrix, m_localName))
        {
            store.settings.machineMatrixString = MatrixToSettings(m_matrix);
            dirty = true;
        }
        m_pool = mwb::MachinePool::Parse(store.settings.machinePool);
        if (m_pool.Learn(m_localName, m_localId) != mwb::MachinePool::LearnResult::Rejected)
        {
            const auto serialized = m_pool.Serialize();
            if (serialized != store.settings.machinePool)
            {
                store.settings.machinePool = serialized;
                dirty = true;
            }
        }

        if (store.settings.packageId > 0 && store.settings.packageId <= INT32_MAX)
        {
            m_net.SeedPackageId(static_cast<int32_t>(store.settings.packageId));
        }
        m_lastSavedPackageId = m_net.CurrentPackageId();

        if (dirty && !store.SaveToFile(m_settingsPath))
        {
            Logger::warn(L"MWB: failed to save {}", m_settingsPath);
        }
        m_settings = store.settings;
        m_desId.store(m_localId);
        PublishSnapshot();
        Logger::info(L"MWB: local machine '{}' id {}", m_localName, m_localId);
        return true;
    }

    bool App::CreateMainWindow()
    {
        m_taskbarCreatedMsg = RegisterWindowMessageW(L"TaskbarCreated");
        m_icon = static_cast<HICON>(LoadImageW(m_instance, MAKEINTRESOURCEW(IDI_MWB_LOGO), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));

        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = WndProc;
        wc.hInstance = m_instance;
        wc.hIcon = m_icon;
        wc.lpszClassName = kMainWindowClass;
        if (RegisterClassExW(&wc) == 0)
        {
            Logger::error("MWB: RegisterClassExW failed: {}", GetLastError());
            return false;
        }
        // Hidden top-level (not message-only) so the module's WM_CLOSE fallback can find it.
        m_hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, kMainWindowClass, kAppTitle, WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, m_instance, this);
        if (m_hwnd == nullptr)
        {
            Logger::error("MWB: CreateWindowExW failed: {}", GetLastError());
            return false;
        }
        m_tray.Create(m_hwnd, WM_APP_TRAY, m_icon);
        UpdateTooltip();
        AddClipboardFormatListener(m_hwnd);
        WTSRegisterSessionNotification(m_hwnd, NOTIFY_FOR_THIS_SESSION);
        SetTimer(m_hwnd, kTickTimerId, kTickMs, nullptr);
        m_pairing = std::make_unique<PairingDialog>(*this);
        if (!m_keyStatus.empty())
        {
            m_tray.ShowBalloon(kAppTitle, m_keyStatus);
        }
        return true;
    }

    void App::Shutdown()
    {
        Logger::info("MWB: shutting down");
        if (m_pairing)
        {
            m_pairing->Close();
        }
        // Restore local control first so nothing stays swallowed.
        m_desId.store(m_localId);
        m_hooks.Stop();

        if (m_net.IsRunning())
        {
            SendSimple(mwb::PackageType::ByeBye, mwb::ID_ALL);
            m_net.Flush(kByeByeFlushMs);
        }
        if (m_hwnd != nullptr)
        {
            RemoveClipboardFormatListener(m_hwnd);
            WTSUnRegisterSessionNotification(m_hwnd);
            KillTimer(m_hwnd, kTickTimerId);
        }
        m_tray.Destroy();
        m_clipboard.Stop(kThreadJoinMs);
        m_net.Stop(kThreadJoinMs);
        m_background.JoinAll(kThreadJoinMs);

        const Point pos = CursorPos();
        const int32_t packageId = m_net.CurrentPackageId();
        SaveSettings([&](mwb::MwbSettings& s) {
            s.packageId = packageId;
            s.lastX = pos.x;
            s.lastY = pos.y;
        });
        if (m_hwnd != nullptr && IsWindow(m_hwnd))
        {
            DestroyWindow(m_hwnd);
        }
        m_hwnd = nullptr;
        UnregisterClassW(kMainWindowClass, m_instance);
    }

    bool App::IsSessionAllowed()
    {
        DWORD sessionId = 0;
        if (!ProcessIdToSessionId(GetCurrentProcessId(), &sessionId))
        {
            return false;
        }
        const DWORD console = WTSGetActiveConsoleSessionId();
        mwb::SessionPolicyInputs in;
        in.debugBuild = mwb::IsDebugBuild();
        {
            std::scoped_lock l(m_lock);
            in.settingAllowNonConsole = m_settings.allowNonConsoleSessions;
        }
        in.envAllowNonConsole = mwb::ReadAllowNonConsoleEnv();
        in.serviceMode = false;
        in.runningAsSystem = mwb::IsRunningAsSystem();
        in.desktopName = mwb::CurrentDesktopName();
        const int64_t active = console == 0xFFFFFFFF ? -1 : static_cast<int64_t>(console);
        return mwb::IsSessionAllowed(static_cast<int64_t>(sessionId), active, mwb::AllowNonConsoleSessions(in));
    }

    void App::EvaluateSession()
    {
        const bool allowed = IsSessionAllowed();
        if (allowed == m_sessionAllowed)
        {
            if (!allowed)
            {
                SetTimer(m_hwnd, kSessionRetryTimerId, kSessionRetryMs, nullptr);
            }
            return;
        }
        m_sessionAllowed = allowed;
        if (allowed)
        {
            Logger::info("MWB: console session active");
            KillTimer(m_hwnd, kSessionRetryTimerId);
            RestartNetwork();
        }
        else
        {
            Logger::info("MWB: not the physical console session; pausing");
            if (m_net.IsRunning())
            {
                SendSimple(mwb::PackageType::ByeBye, mwb::ID_ALL);
                m_net.Flush(kByeByeFlushMs);
            }
            StopNetwork();
            SetTimer(m_hwnd, kSessionRetryTimerId, kSessionRetryMs, nullptr);
        }
        UpdateTooltip();
    }

    // ---------------------------------------------------------------------------------------------
    // Window / UI thread
    // ---------------------------------------------------------------------------------------------

    LRESULT CALLBACK App::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
    {
        if (msg == WM_NCCREATE)
        {
            const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        }
        auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (app == nullptr || app->m_hwnd == nullptr)
        {
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }
        try
        {
            return app->HandleMessage(msg, wParam, lParam);
        }
        catch (...)
        {
            Logger::error("MWB: exception in window procedure");
            return 0;
        }
    }

    LRESULT App::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam)
    {
        if (msg == m_taskbarCreatedMsg && m_taskbarCreatedMsg != 0)
        {
            m_tray.Recreate();
            return 0;
        }
        switch (msg)
        {
        case WM_APP_INVOKE:
        {
            std::unique_ptr<std::function<void()>> fn(reinterpret_cast<std::function<void()>*>(lParam));
            if (fn && *fn)
            {
                (*fn)();
            }
            return 0;
        }
        case WM_APP_TRAY:
            switch (LOWORD(lParam))
            {
            case WM_CONTEXTMENU:
            case WM_RBUTTONUP:
            case NIN_SELECT:
            case NIN_KEYSELECT:
                OnTrayMenu();
                break;
            case WM_LBUTTONDBLCLK:
                m_pairing->Show();
                break;
            default:
                break;
            }
            return 0;
        case WM_APP_STATUS_CHANGED:
            UpdateTooltip();
            return 0;
        case WM_APP_SETTINGS_CHANGED:
            SetTimer(m_hwnd, kSettingsDebounceTimerId, kSettingsDebounceMs, nullptr);
            return 0;
        case WM_TIMER:
            if (wParam == kTickTimerId)
            {
                OnTick();
            }
            else if (wParam == kSettingsDebounceTimerId)
            {
                KillTimer(m_hwnd, kSettingsDebounceTimerId);
                ReloadSettings();
            }
            else if (wParam == kSessionRetryTimerId)
            {
                EvaluateSession();
            }
            return 0;
        case WM_CLIPBOARDUPDATE:
            OnClipboardUpdate();
            return 0;
        case WM_WTSSESSION_CHANGE:
            if (wParam == WTS_SESSION_LOCK || wParam == WTS_SESSION_LOGOFF)
            {
                Logger::info("MWB: session locked/logged off (event {}); pausing and disconnecting", static_cast<unsigned>(wParam));
                m_sessionLocked = true;
                SwitchTo(m_localId, std::nullopt);
                if (m_net.IsRunning())
                {
                    SendSimple(mwb::PackageType::ByeBye, mwb::ID_ALL);
                    m_net.Flush(kByeByeFlushMs);
                }
                StopNetwork();
                UpdateTooltip();
            }
            else if (wParam == WTS_SESSION_UNLOCK)
            {
                Logger::info("MWB: session unlocked; resuming");
                m_sessionLocked = false;
                m_keys.Clear();
                EvaluateSession();
                if (m_sessionAllowed && !m_net.IsRunning())
                {
                    StartNetwork();
                }
                UpdateTooltip();
            }
            else if (wParam == WTS_CONSOLE_CONNECT || wParam == WTS_CONSOLE_DISCONNECT || wParam == WTS_SESSION_LOGON)
            {
                if (wParam == WTS_SESSION_LOGON)
                {
                    m_sessionLocked = false;
                }
                m_keys.Clear();
                EvaluateSession();
            }
            return 0;
        case WM_DISPLAYCHANGE:
            return 0;
        case WM_QUERYENDSESSION:
            return TRUE;
        case WM_ENDSESSION:
            if (wParam != 0)
            {
                DestroyWindow(m_hwnd);
            }
            return 0;
        case WM_CLOSE:
            DestroyWindow(m_hwnd);
            return 0;
        case WM_DESTROY:
            m_tray.Destroy();
            PostQuitMessage(0);
            return 0;
        default:
            break;
        }
        return DefWindowProcW(m_hwnd, msg, wParam, lParam);
    }

    void App::PostInvoke(std::function<void()> fn)
    {
        const HWND hwnd = m_hwnd;
        if (hwnd == nullptr)
        {
            return;
        }
        auto heap = std::make_unique<std::function<void()>>(std::move(fn));
        if (PostMessageW(hwnd, WM_APP_INVOKE, 0, reinterpret_cast<LPARAM>(heap.get())))
        {
            heap.release();
        }
    }

    void App::Balloon(const std::wstring& text, bool networkOrClipboardStatus)
    {
        if (networkOrClipboardStatus && !Snap()->settings.showClipboardAndNetworkStatusMessages)
        {
            return;
        }
        PostInvoke([this, text]() { m_tray.ShowBalloon(kAppTitle, text); });
    }

    void App::UpdateTooltip()
    {
        std::wstring tip;
        if (!m_sessionAllowed)
        {
            tip = L"Not physical console session.";
        }
        else if (m_sessionLocked)
        {
            tip = std::format(L"{} \u2014 paused (session locked)", kAppTitle);
        }
        else
        {
            tip = std::format(L"{} \u2014 {} connected", kAppTitle, m_net.ConnectedCount());
        }
        m_tray.SetTooltip(tip);
    }

    void App::OnTrayMenu()
    {
        TrayMenuState state;
        const auto snap = Snap();
        const auto peers = m_net.Peers();
        for (const auto& name : snap->matrix.slots)
        {
            if (name.empty())
            {
                continue;
            }
            TrayMenuState::Machine m;
            m.name = name;
            if (mwb::EqualsIgnoreCase(name, snap->localName))
            {
                m.status = L"this PC";
            }
            else
            {
                const bool connected = std::ranges::any_of(peers, [&](const PeerStatus& p) { return mwb::EqualsIgnoreCase(p.name, name); });
                m.status = connected ? L"connected" : L"not connected";
            }
            state.machines.push_back(std::move(m));
        }
        state.switchAll = m_desId.load() == mwb::ID_ALL;
        state.easyMouse = snap->settings.easyMouse != static_cast<int>(mwb::EasyMouseMode::Disable);
        state.easyMouseToggleable = snap->settings.easyMouse == 0 || snap->settings.easyMouse == 1;
        state.showExit = m_runnerPid == 0;

        switch (m_tray.ShowMenu(state))
        {
        case kCmdPair:
            m_pairing->Show();
            break;
        case kCmdReconnect:
            RestartNetwork();
            break;
        case kCmdSwitchAll:
            SwitchTo(m_desId.load() == mwb::ID_ALL ? snap->localId : mwb::ID_ALL, std::nullopt);
            break;
        case kCmdEasyMouse:
            ToggleEasyMouse(false);
            break;
        case kCmdOpenSettings:
            OpenSettingsFile();
            break;
        case kCmdExit:
            PostMessageW(m_hwnd, WM_CLOSE, 0, 0);
            break;
        default:
            break;
        }
    }

    void App::OpenSettingsFile()
    {
        if (GetFileAttributesW(m_settingsPath.c_str()) == INVALID_FILE_ATTRIBUTES)
        {
            SaveSettings([](mwb::MwbSettings&) {});
        }
        ShellExecuteW(nullptr, L"open", m_settingsPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }

    void App::ToggleEasyMouse(bool fromHotkey)
    {
        int newValue = 0;
        {
            std::scoped_lock l(m_lock);
            if (m_settings.easyMouse != 0 && m_settings.easyMouse != 1)
            {
                return;
            }
            newValue = m_settings.easyMouse == 0 ? 1 : 0;
        }
        SaveSettings([&](mwb::MwbSettings& s) { s.easyMouse = newValue; });
        if (fromHotkey)
        {
            m_tray.ShowBalloon(kAppTitle, std::format(L"Easy Mouse has been toggled to {} by a hotkey.", newValue == 1 ? L"Enable" : L"Disable"));
        }
    }

    void App::LockAll()
    {
        const auto snap = Snap();
        const auto& hk = snap->settings.lockMachineShortcut;
        std::vector<std::pair<uint32_t, int32_t>> keys;
        if (hk.win)
        {
            keys.emplace_back(VK_LWIN, mwb::LLKHF_EXTENDED_FLAG);
        }
        if (hk.ctrl)
        {
            keys.emplace_back(VK_LCONTROL, 0);
        }
        if (hk.alt)
        {
            keys.emplace_back(VK_LMENU, mwb::LLKHF_ALTDOWN_FLAG);
        }
        if (hk.shift)
        {
            keys.emplace_back(VK_LSHIFT, 0);
        }
        keys.emplace_back(static_cast<uint32_t>(hk.code), 0);

        // Temporarily multiple mode: everyone (including stock MWB peers) receives the hotkey and locks.
        const uint32_t previous = m_desId.exchange(mwb::ID_ALL);
        for (const auto& [vk, flags] : keys)
        {
            SendKey(mwb::ID_ALL, vk, flags);
        }
        for (auto it = keys.rbegin(); it != keys.rend(); ++it)
        {
            SendKey(mwb::ID_ALL, it->first, it->second | mwb::LLKHF_UP_FLAG);
        }
        m_desId.store(previous);
        SwitchTo(snap->localId, std::nullopt);
        LockWorkStation();
    }

    void App::OnTick()
    {
        const uint64_t now = NowMs();

        if (m_net.IsRunning())
        {
            if (now - m_lastUpdateSocketsMs >= kUpdateClientSocketsMs)
            {
                m_lastUpdateSocketsMs = now;
                m_net.UpdateClientSockets();
            }

            if (now - m_lastBeatMs >= kHeartbeatMs)
            {
                m_lastBeatMs = now;
                const auto snap = Snap();
                const uint64_t lastInput = m_lastRealInputMs.load();
                const bool input = lastInput != m_lastInputAtBeat;
                m_lastInputAtBeat = lastInput;
                if (snap->settings.blockScreenSaverOnOtherMachines && input && now - m_lastPlainHeartbeatMs < kForcedHeartbeatMs)
                {
                    SendHeartbeat(mwb::PackageType::Awake);
                }
                else
                {
                    SendHeartbeat(mwb::PackageType::Heartbeat);
                    m_lastPlainHeartbeatMs = now;
                }

                // Drop connections that have been silent for HEARTBEAT_TIMEOUT.
                std::vector<uint32_t> dead;
                {
                    std::scoped_lock l(m_lock);
                    for (const auto& [id, heard] : m_lastHeard)
                    {
                        if (now - heard > mwb::HEARTBEAT_TIMEOUT_MS)
                        {
                            dead.push_back(id);
                        }
                    }
                }
                for (const auto id : dead)
                {
                    Logger::info("MWB: machine {} timed out", id);
                    m_net.DropPeer(id);
                }
            }
        }

        if (now - m_lastPackageIdSaveMs >= kPackageIdSaveMs)
        {
            m_lastPackageIdSaveMs = now;
            const int32_t id = m_net.CurrentPackageId();
            if (id != m_lastSavedPackageId)
            {
                m_lastSavedPackageId = id;
                SaveSettings([id](mwb::MwbSettings& s) { s.packageId = id; });
            }
        }

        const size_t connected = m_net.ConnectedCount();
        if (connected != m_lastConnectedCount)
        {
            m_lastConnectedCount = connected;
            UpdateTooltip();
        }

        {
            std::scoped_lock l(m_lock);
            if (m_shortcutSyncStatus.inProgress && now - m_shortcutSyncRequestedMs >= 5000)
            {
                m_shortcutSyncStatus.inProgress = false;
                m_shortcutSyncStatus.isError = true;
                m_shortcutSyncStatus.message = std::format(L"No response from {} (requires Tailored PowerToys).", m_shortcutSyncPeerName);
                m_shortcutSyncPeerId = 0;
            }
        }
    }

    // ---------------------------------------------------------------------------------------------
    // Settings
    // ---------------------------------------------------------------------------------------------

    void App::PublishSnapshot()
    {
        auto snap = std::make_shared<Snapshot>();
        {
            snap->settings = m_settings;
            snap->matrix = m_matrix;
            snap->localName = m_localName;
            snap->localId = m_localId;
        }
        m_snapshot.store(std::move(snap));
    }

    void App::SaveSettings(const std::function<void(mwb::MwbSettings&)>& mutate)
    {
        std::scoped_lock l(m_lock);
        // Read-modify-write so unrelated keys written by the Settings GUI are preserved.
        auto store = mwb::SettingsStore::LoadFromFile(m_settingsPath);
        mutate(store.settings);
        if (!store.SaveToFile(m_settingsPath))
        {
            Logger::warn(L"MWB: failed to save {}", m_settingsPath);
        }
        mutate(m_settings);
        PublishSnapshot();
    }

    void App::ReloadSettings()
    {
        const auto store = mwb::SettingsStore::LoadFromFile(m_settingsPath);
        if (!store.loadedFromFile)
        {
            return;
        }
        const auto& ns = store.settings;
        bool restart = false;
        bool matrixChanged = false;
        {
            std::scoped_lock l(m_lock);
            const auto& os = m_settings;
            restart = ns.securityKey != os.securityKey || ns.tcpPort != os.tcpPort || ns.name2IP != os.name2IP;
            matrixChanged = ns.machineMatrixString != os.machineMatrixString || ns.matrixOneRow != os.matrixOneRow || ns.wrapMouse != os.wrapMouse;
            if (ns.useService && !m_loggedUseService)
            {
                Logger::warn("MWB: UseService=true is ignored (service mode is deferred in this build)");
                m_loggedUseService = true;
            }
            const int64_t keepMachineId = m_localId;
            m_settings = ns;
            m_settings.machineId = keepMachineId;
            if (matrixChanged)
            {
                m_matrix = MatrixFromSettings(m_settings);
            }
            PublishSnapshot();
        }
        if (restart)
        {
            Logger::info("MWB: key/port changed; reconnecting");
            const auto resolved = mwb::ResolveStoredKey(ns.securityKey);
            if (resolved.status == mwb::StoredKeyStatus::Generated)
            {
                ApplyKey(resolved.storedValue, true);
            }
            else
            {
                std::scoped_lock l(m_lock);
                m_key = resolved.status == mwb::StoredKeyStatus::Ok ? resolved.key : std::wstring();
                m_keyStatus = resolved.status == mwb::StoredKeyStatus::Ok ? std::wstring() :
                              (resolved.status == mwb::StoredKeyStatus::ModeMismatch ? std::wstring(L"Pairing key must be re-entered") : std::wstring(mwb::KeyValidationError));
                m_generatedKey = false;
            }
            ComputeMagicAndRestart();
        }
        else if (matrixChanged)
        {
            m_net.SetMatrixNames(MatrixToSettings(Snap()->matrix));
            BroadcastMatrix();
            m_net.UpdateClientSockets();
        }
    }

    void App::ApplyKey(const std::wstring& storedValue, bool generated)
    {
        SaveSettings([&](mwb::MwbSettings& s) { s.securityKey = storedValue; });
        std::scoped_lock l(m_lock);
        m_key = mwb::NormalizeKey(storedValue);
        m_keyStatus.clear();
        m_generatedKey = generated;
    }

    // ---------------------------------------------------------------------------------------------
    // Network control
    // ---------------------------------------------------------------------------------------------

    void App::ComputeMagicAndRestart()
    {
        StopNetwork();
        std::wstring key;
        uint64_t generation = 0;
        {
            std::scoped_lock l(m_lock);
            key = m_key;
            generation = ++m_magicGeneration;
            m_magicReady = false;
        }
        UpdateTooltip();
        if (key.empty())
        {
            return;
        }
        // 50001 x SHA-512: off the UI thread.
        m_background.Spawn([this, key, generation]() {
            const uint32_t magic = mwb::Get24BitHash(key);
            PostInvoke([this, magic, generation]() {
                {
                    std::scoped_lock l(m_lock);
                    if (generation != m_magicGeneration)
                    {
                        return;
                    }
                    m_magic = magic;
                    m_magicReady = true;
                }
                RestartNetwork();
            });
        });
    }

    void App::StartNetwork()
    {
        if (!m_sessionAllowed || m_sessionLocked || m_net.IsRunning())
        {
            return;
        }
        NetConfig cfg;
        {
            std::scoped_lock l(m_lock);
            if (!m_magicReady || m_key.empty())
            {
                return;
            }
            cfg.key = m_key;
            cfg.magic = m_magic;
            cfg.port = static_cast<uint16_t>(m_settings.tcpPort > 0 && m_settings.tcpPort < 65535 ? m_settings.tcpPort : mwb::DefaultTcpPort);
            cfg.localId = m_localId;
            cfg.localName = m_localName;
            cfg.generatedKey = m_generatedKey;
            cfg.name2Ip = m_settings.name2IP;
        }
        m_sentHello.store(false);
        if (!m_net.Start(cfg))
        {
            m_tray.ShowBalloon(kAppTitle, std::format(L"Cannot listen on TCP port {}. Another program may be using it.", cfg.port + 1));
            return;
        }
        m_net.SetMatrixNames(MatrixToSettings(Snap()->matrix));
        m_lastUpdateSocketsMs = 0;

        if (!m_hooks.Running())
        {
            m_hooks.Start([this](WPARAM m, const MSLLHOOKSTRUCT& d) { return OnMouseHook(m, d); },
                          [this](WPARAM m, const KBDLLHOOKSTRUCT& d) { return OnKeyboardHook(m, d); });
        }
        m_net.UpdateClientSockets();
        m_lastUpdateSocketsMs = NowMs();
        UpdateTooltip();
    }

    void App::StopNetwork()
    {
        SwitchTo(m_localId, std::nullopt);
        m_hooks.Stop();
        m_keys.Clear();
        m_controllerId.store(0);
        ReleaseInjectedKeys();
        if (m_net.IsRunning())
        {
            m_clipboard.Stop(kThreadJoinMs);
            m_net.Stop(kThreadJoinMs);
        }
        m_lastConnectedCount = static_cast<size_t>(-1);
    }

    void App::RestartNetwork()
    {
        StopNetwork();
        StartNetwork();
        if (m_hwnd != nullptr)
        {
            UpdateTooltip();
        }
    }

    void App::BroadcastMatrix()
    {
        const auto snap = Snap();
        for (auto p : mwb::EncodeMatrixPackets(snap->matrix))
        {
            m_net.Send(p);
        }
    }

    void App::SendSimple(mwb::PackageType type, uint32_t des)
    {
        auto p = MakePacket(type, des);
        p.SetMachineName(Snap()->localName);
        m_net.Send(p);
    }

    void App::SendHeartbeat(mwb::PackageType type)
    {
        SendSimple(type, mwb::ID_ALL);
    }

    void App::LearnPeer(uint32_t id, const std::wstring& name)
    {
        if (!mwb::IsValidMachineId(id) || mwb::IsBlank(name))
        {
            return;
        }
        bool changed = false;
        std::wstring serialized;
        {
            std::scoped_lock l(m_lock);
            const auto before = m_pool.ResolveId(name);
            const auto result = m_pool.Learn(name, id, NowMs());
            if (result == mwb::MachinePool::LearnResult::Rejected)
            {
                Logger::warn(L"MWB: machine pool full; '{}' rejected (the 5th machine)", name);
            }
            changed = result == mwb::MachinePool::LearnResult::Added || (before && *before != id);
            serialized = m_pool.Serialize();
            auto it = std::ranges::find_if(m_lastHeard, [id](const auto& e) { return e.first == id; });
            if (it == m_lastHeard.end())
            {
                m_lastHeard.emplace_back(id, NowMs());
            }
            else
            {
                it->second = NowMs();
            }
        }
        if (changed)
        {
            PostInvoke([this, serialized]() { SaveSettings([&](mwb::MwbSettings& s) { s.machinePool = serialized; }); });
        }
    }

    std::optional<uint32_t> App::ResolveMachineId(std::wstring_view name)
    {
        const auto snap = Snap();
        if (mwb::EqualsIgnoreCase(name, snap->localName))
        {
            return snap->localId;
        }
        if (auto id = m_net.IdForName(name))
        {
            return id;
        }
        return std::nullopt;
    }

    // ---------------------------------------------------------------------------------------------
    // INetEvents
    // ---------------------------------------------------------------------------------------------

    void App::OnPeerIdentified(uint32_t peerId, const std::wstring& peerName)
    {
        LearnPeer(peerId, peerName);
        bool addedToMatrix = false;
        std::vector<std::wstring> matrixNames;
        {
            std::scoped_lock l(m_lock);
            if (EnsureInMatrix(m_matrix, peerName))
            {
                matrixNames = MatrixToSettings(m_matrix);
                PublishSnapshot();
                addedToMatrix = true;
            }
        }
        if (addedToMatrix)
        {
            Logger::info(L"MWB: added '{}' to machine matrix; syncing layout", peerName);
            m_net.SetMatrixNames(std::move(matrixNames));
            BroadcastMatrix();
            PostInvoke([this]() {
                SaveSettings([this](mwb::MwbSettings& s) { s.machineMatrixString = MatrixToSettings(m_matrix); });
            });
        }
        if (!m_sentHello.exchange(true))
        {
            SendSimple(mwb::PackageType::Hello, mwb::ID_ALL);
            SendHeartbeat(mwb::PackageType::Heartbeat);
        }
        Balloon(std::format(L"Connected to {}.", peerName), true);
        PostMessageW(m_hwnd, WM_APP_STATUS_CHANGED, 0, 0);
    }

    void App::OnPeerDisconnected(uint32_t peerId)
    {
        const auto snap = Snap();
        if (m_desId.load() == peerId)
        {
            SwitchTo(snap->localId, std::nullopt);
        }
        uint32_t expected = peerId;
        m_controllerId.compare_exchange_strong(expected, 0);
        {
            std::scoped_lock l(m_lock);
            std::erase_if(m_lastHeard, [peerId](const auto& e) { return e.first == peerId; });
            if (m_shortcutSyncStatus.inProgress && m_shortcutSyncPeerId == peerId)
            {
                m_shortcutSyncStatus.inProgress = false;
                m_shortcutSyncStatus.isError = true;
                m_shortcutSyncStatus.message = std::format(L"{} disconnected during shortcut sync.", m_shortcutSyncPeerName);
                m_shortcutSyncPeerId = 0;
            }
        }
        PostMessageW(m_hwnd, WM_APP_STATUS_CHANGED, 0, 0);
    }

    void App::OnAuthFailure(mwb::AuthError error, const std::wstring& peer)
    {
        const uint64_t now = NowMs();
        const uint64_t last = m_lastAuthBalloonMs.load();
        if (last != 0 && now - last < 60000)
        {
            return;
        }
        m_lastAuthBalloonMs.store(now);
        switch (error)
        {
        case mwb::AuthError::UnsupportedProtocolVersion:
            Balloon(std::wstring(mwb::AuthErrorMessage(error)), false);
            break;
        case mwb::AuthError::KeyConfirmationFailed:
            Balloon(std::format(L"Security key mismatch with {}.", peer), true);
            break;
        default:
            break;
        }
    }

    void App::OnClipboardSocket(mwb::SocketHandle socket)
    {
        m_clipboard.HandleServerSocket(socket);
    }

    void App::OnSmallClipboard(mwb::PackageType type, mwb::Bytes data, uint32_t peerId)
    {
        const auto snap = Snap();
        if (!snap->settings.shareClipboard)
        {
            return;
        }
        auto payload = std::make_unique<ClipboardPayload>();
        if (type == mwb::PackageType::ClipboardText)
        {
            auto text = mwb::DecodeTextClipboard(data);
            if (!text || text->Empty())
            {
                return;
            }
            payload->kind = ClipboardPayload::Kind::Text;
            payload->text = std::move(*text);
        }
        else
        {
            // Trailing zero padding is tolerated by WIC decoders.
            auto dib = PngToDib(data);
            if (!dib)
            {
                return;
            }
            payload->kind = ClipboardPayload::Kind::Image;
            payload->dib = std::move(*dib);
            payload->png = std::move(data);
        }
        Logger::trace("MWB: small clipboard from {}", peerId);
        ClipReceived(std::move(payload));
    }

    void App::OnShortcutsData(mwb::Bytes data, uint32_t peerId)
    {
        std::wstring peerName;
        {
            std::scoped_lock l(m_lock);
            if (!m_shortcutSyncStatus.inProgress || m_shortcutSyncPeerId != peerId)
            {
                Logger::warn("MWB: ignoring unsolicited shortcut sync payload from peer {}", peerId);
                return;
            }
            peerName = m_shortcutSyncPeerName;
        }

        std::string json(reinterpret_cast<const char*>(data.data()), data.size());
        PostInvoke([this, json = std::move(json), peerId, peerName = std::move(peerName)]() {
            const ShortcutApplyResult result = ApplyShortcutsSnapshotJson(
                PTSettingsHelper::get_root_save_folder_location(),
                json,
                m_hwnd);
            {
                std::scoped_lock l(m_lock);
                if (m_shortcutSyncPeerId == peerId)
                {
                    m_shortcutSyncPeerId = 0;
                    m_shortcutSyncStatus.inProgress = false;
                    m_shortcutSyncStatus.isError = !result.ok;
                    if (result.ok)
                    {
                        m_shortcutSyncStatus.message = std::format(L"Synced {} shortcuts from {}.", result.shortcutsApplied, peerName);
                    }
                    else
                    {
                        m_shortcutSyncStatus.message = result.error.empty() ? L"Failed to apply synced shortcuts." : result.error;
                    }
                }
            }
            if (result.ok)
            {
                Logger::info(L"MWB: applied {} synced shortcuts across {} modules from {}", result.shortcutsApplied, result.modulesUpdated, peerName);
            }
            else
            {
                Logger::warn(L"MWB: failed applying synced shortcuts from {}: {}", peerName, result.error);
            }
        });
    }

    void App::OnPacket(const mwb::Packet& p, uint32_t peerId)
    {
        const auto snap = Snap();
        const uint32_t local = snap->localId;
        {
            std::scoped_lock l(m_lock);
            auto it = std::ranges::find_if(m_lastHeard, [peerId](const auto& e) { return e.first == peerId; });
            if (it != m_lastHeard.end())
            {
                it->second = NowMs();
            }
        }

        switch (mwb::ClassifyPacket(p.TypeValue()))
        {
        case mwb::DispatchKind::Keyboard:
            if (mwb::IsAddressedTo(p, local))
            {
                const auto key = mwb::DecodeKeyboard(p);
                {
                    std::scoped_lock l(m_injectedLock);
                    m_injectedKeys.Update(key.vk, !key.keyUp);
                }
                InjectKey(key);
            }
            break;
        case mwb::DispatchKind::Mouse:
            if (mwb::IsAddressedTo(p, local))
            {
                const uint32_t des = m_desId.load();
                if (des != local && p.Des() == local)
                {
                    // Another machine took control of us.
                    SwitchTo(local, std::nullopt);
                }
                m_controllerId.store(p.Src());
                const Point pos = InjectMouse(p);
                if (p.MouseFlags() == mwb::WM_MOUSEMOVE_ID && p.Des() == local)
                {
                    ControlledEdgeCheck(pos, p.Src());
                }
            }
            break;
        case mwb::DispatchKind::NextMachine:
        {
            if (p.Des() != local && p.Des() != mwb::ID_ALL)
            {
                break;
            }
            const uint32_t target = static_cast<uint32_t>(p.WheelDelta());
            int32_t x = p.MouseX();
            int32_t y = p.MouseY();
            if (mwb::IsPixelSwitchLocation(x) || mwb::IsPixelSwitchLocation(y))
            {
                const Rect primary = PrimaryScreenRect();
                x = ToUniversal(x - mwb::XY_BY_PIXEL, primary.left, primary.Width());
                y = ToUniversal(y - mwb::XY_BY_PIXEL, primary.top, primary.Height());
            }
            if (target == local || m_net.IsConnected(target))
            {
                SwitchTo(target, Point{ ClampUniversal(x), ClampUniversal(y) });
            }
            break;
        }
        case mwb::DispatchKind::Heartbeat:
        {
            LearnPeer(p.Src(), p.MachineName());
            bool generated = false;
            {
                std::scoped_lock l(m_lock);
                generated = m_generatedKey;
            }
            if (p.Type() == mwb::PackageType::Heartbeat_ex || generated)
            {
                SendSimple(mwb::PackageType::Heartbeat_ex_l2, mwb::ID_ALL);
            }
            break;
        }
        case mwb::DispatchKind::HeartbeatExL2:
            Logger::info("MWB: pairing key confirmed by {}", p.Src());
            SendSimple(mwb::PackageType::Heartbeat_ex_l3, mwb::ID_ALL);
            break;
        case mwb::DispatchKind::HeartbeatExL3:
            Logger::info("MWB: pairing key confirmed by {}", p.Src());
            break;
        case mwb::DispatchKind::Awake:
            LearnPeer(p.Src(), p.MachineName());
            if (NowMs() - m_lastRealInputMs.load() > 30000)
            {
                NudgeIdle();
            }
            break;
        case mwb::DispatchKind::Hello:
            LearnPeer(p.Src(), p.MachineName());
            SendHeartbeat(mwb::PackageType::Heartbeat);
            break;
        case mwb::DispatchKind::ByeBye:
            if (m_desId.load() == p.Src())
            {
                SwitchTo(local, std::nullopt);
            }
            break;
        case mwb::DispatchKind::ClipboardBeat:
        {
            std::scoped_lock l(m_beatLock);
            m_beatHolder = p.Src();
            m_beatHolderName = p.MachineName();
            if (m_beatHolderName.empty())
            {
                std::scoped_lock l2(m_lock);
                m_beatHolderName = m_pool.ResolveName(p.Src()).value_or(L"");
            }
            m_beatMs = NowMs();
            break;
        }
        case mwb::DispatchKind::MachineSwitched:
            if (p.Des() == local)
            {
                MaybePullClipboard();
            }
            break;
        case mwb::DispatchKind::ClipboardAsk:
            if (p.Des() == local && snap->settings.shareClipboard)
            {
                m_clipboard.Push(p.MachineName());
            }
            break;
        case mwb::DispatchKind::ShortcutsAsk:
            if (p.Des() == local)
            {
                const uint32_t requesterId = peerId;
                m_background.Spawn([this, requesterId]() {
                    const std::string json = ExportShortcutsSnapshotJson(PTSettingsHelper::get_root_save_folder_location());
                    const std::span<const uint8_t> bytes(reinterpret_cast<const uint8_t*>(json.data()), json.size());
                    for (const auto& pkt : mwb::ChunkShortcutsPayload(bytes, requesterId))
                    {
                        m_net.Send(pkt);
                    }
                    Logger::info("MWB: sent {} bytes of PowerToys shortcuts to peer {}", json.size(), requesterId);
                });
            }
            break;
        case mwb::DispatchKind::HideMouse:
            if (p.Des() == local || p.Des() == mwb::ID_ALL)
            {
                m_controllerId.store(0);
                ParkLocalCursor(snap->settings.hideMouseAtScreenEdge);
                ReleaseInjectedKeys();
            }
            break;
        case mwb::DispatchKind::Matrix:
        {
            mwb::MatrixApplyResult result = mwb::MatrixApplyResult::Ignored;
            mwb::MachineMatrix completed;
            {
                std::scoped_lock l(m_lock);
                result = mwb::ApplyMatrixPacket(m_incomingMatrix, p);
                completed = m_incomingMatrix;
            }
            if (result == mwb::MatrixApplyResult::Completed)
            {
                Logger::info("MWB: matrix received from {}", peerId);
                PostInvoke([this, completed]() {
                    SaveSettings([&](mwb::MwbSettings& s) {
                        s.machineMatrixString = MatrixToSettings(completed);
                        s.matrixOneRow = completed.oneRow;
                        s.wrapMouse = completed.circle;
                    });
                    {
                        std::scoped_lock l(m_lock);
                        m_matrix = completed;
                        PublishSnapshot();
                    }
                    m_net.SetMatrixNames(MatrixToSettings(completed));
                    m_net.UpdateClientSockets();
                });
            }
            break;
        }
        case mwb::DispatchKind::Deferred:
        case mwb::DispatchKind::SmallClipboard:
        case mwb::DispatchKind::Ignore:
        case mwb::DispatchKind::ProtocolError:
        default:
            break;
        }
    }

    // ---------------------------------------------------------------------------------------------
    // IClipboardHost
    // ---------------------------------------------------------------------------------------------

    uint32_t App::ClipLocalId()
    {
        return Snap()->localId;
    }

    std::wstring App::ClipLocalName()
    {
        return Snap()->localName;
    }

    std::wstring App::ClipKey()
    {
        std::scoped_lock l(m_lock);
        return m_key;
    }

    uint16_t App::ClipPort()
    {
        const int port = Snap()->settings.tcpPort;
        return static_cast<uint16_t>(port > 0 && port < 65535 ? port : mwb::DefaultTcpPort);
    }

    std::wstring App::ClipName2Ip()
    {
        return Snap()->settings.name2IP;
    }

    bool App::ClipTransferFileEnabled()
    {
        const auto snap = Snap();
        return snap->settings.shareClipboard && snap->settings.transferFile;
    }

    std::optional<uint32_t> App::ClipResolvePoolName(std::wstring_view name)
    {
        if (auto id = m_net.IdForName(name))
        {
            return id;
        }
        std::scoped_lock l(m_lock);
        return m_pool.ResolveId(name);
    }

    bool App::ClipHasMessageConnection(uint32_t id)
    {
        return m_net.IsConnected(id);
    }

    std::shared_ptr<const BulkData> App::ClipCurrentBulk()
    {
        std::scoped_lock l(m_lock);
        return m_bulk;
    }

    void App::ClipReceived(std::unique_ptr<ClipboardPayload> payload)
    {
        std::shared_ptr<ClipboardPayload> shared(std::move(payload));
        PostInvoke([this, shared]() {
            m_lastOwnClipboardWriteMs.store(NowMs());
            if (ClipboardSync::Apply(m_hwnd, *shared))
            {
                m_lastOwnClipboardWriteMs.store(NowMs());
                if (shared->kind == ClipboardPayload::Kind::File)
                {
                    Balloon(std::format(L"File received: {}", shared->filePath), true);
                }
            }
        });
    }

    void App::ClipNotice(const std::wstring& message)
    {
        Balloon(message, true);
    }

    void App::ClipPullFailed(uint32_t holderId)
    {
        auto p = MakePacket(mwb::PackageType::ClipboardAsk, holderId);
        p.SetMachineName(Snap()->localName);
        p.SetPostAction(static_cast<uint32_t>(mwb::PostAction::Desktop));
        m_net.Send(p);
    }

    void App::OnClipboardUpdate()
    {
        const auto snap = Snap();
        if (!snap->settings.shareClipboard || !m_net.IsRunning())
        {
            return;
        }
        if (NowMs() - m_lastOwnClipboardWriteMs.load() < kOwnClipboardWriteIgnoreMs)
        {
            return;
        }
        auto captured = ClipboardSync::Capture(m_hwnd, snap->settings.transferFile);
        if (!captured)
        {
            return;
        }
        if (captured->fingerprint == m_lastClipboardFingerprint && !m_switchedSinceClipboard.load())
        {
            return;
        }
        m_lastClipboardFingerprint = captured->fingerprint;
        m_switchedSinceClipboard.store(false);
        {
            std::scoped_lock l(m_beatLock);
            m_beatHolder = 0; // our own data is the latest now
        }

        if (captured->smallType)
        {
            for (auto& p : mwb::ChunkSmallClipboard(captured->smallPayload, *captured->smallType))
            {
                m_net.Send(p);
            }
        }
        else if (captured->bulk)
        {
            {
                std::scoped_lock l(m_lock);
                m_bulk = captured->bulk;
            }
            SendSimple(mwb::PackageType::Clipboard, mwb::ID_ALL);
        }
    }

    void App::MaybePullClipboard()
    {
        uint32_t holder = 0;
        std::wstring name;
        {
            std::scoped_lock l(m_beatLock);
            if (m_beatHolder == 0 || NowMs() - m_beatMs > static_cast<uint64_t>(mwb::BIG_CLIPBOARD_DATA_TIMEOUT_MS))
            {
                return;
            }
            holder = m_beatHolder;
            name = m_beatHolderName;
            m_beatHolder = 0;
        }
        const auto snap = Snap();
        if (!snap->settings.shareClipboard || holder == snap->localId || name.empty())
        {
            return;
        }
        m_clipboard.Pull(name, holder);
    }

    // ---------------------------------------------------------------------------------------------
    // Pair / Setup dialog API
    // ---------------------------------------------------------------------------------------------

    PairingInfo App::GetPairingInfo()
    {
        PairingInfo info;
        const auto peers = m_net.Peers();
        std::scoped_lock l(m_lock);
        info.localName = m_localName;
        info.key = m_settings.securityKey;
        info.keyStatus = m_keyStatus;
        info.matrix = m_matrix;
        info.shortcutSync = m_shortcutSyncStatus;
        for (size_t i = 0; i < mwb::MAX_MACHINE; ++i)
        {
            const auto& name = m_matrix.slots[i];
            if (name.empty())
            {
                info.slotState[i] = SlotState::Empty;
            }
            else if (mwb::EqualsIgnoreCase(name, m_localName))
            {
                info.slotState[i] = SlotState::Local;
            }
            else if (std::ranges::any_of(peers, [&](const PeerStatus& p) { return mwb::EqualsIgnoreCase(p.name, name); }))
            {
                info.slotState[i] = SlotState::Connected;
            }
            else
            {
                info.slotState[i] = SlotState::Offline;
            }
        }
        info.easyMouseEnabled = m_settings.easyMouse != static_cast<int>(mwb::EasyMouseMode::Disable);
        return info;
    }

    void App::RequestGenerateKey()
    {
        PostInvoke([this]() {
            const std::wstring key = mwb::GenerateKey();
            ApplyKey(key, true);
            ComputeMagicAndRestart();
        });
    }

    std::wstring App::RequestConnect(const std::wstring& remoteName, const std::wstring& key)
    {
        const std::wstring name(mwb::Trim(remoteName));
        if (name.empty() || name.size() > mwb::MachineNameSize)
        {
            return L"Enter the other PC's name.";
        }
        if (!mwb::IsValidKey(key))
        {
            return std::wstring(mwb::KeyValidationError);
        }
        const std::wstring normalized = mwb::NormalizeKey(key);
        PostInvoke([this, name, normalized]() {
            mwb::MachineMatrix matrix;
            {
                std::scoped_lock l(m_lock);
                matrix = m_matrix;
            }
            EnsureInMatrix(matrix, name);
            SaveSettings([&](mwb::MwbSettings& s) { s.machineMatrixString = MatrixToSettings(matrix); });
            {
                std::scoped_lock l(m_lock);
                m_matrix = matrix;
                PublishSnapshot();
            }
            ApplyKey(normalized, false);
            ComputeMagicAndRestart();
        });
        return {};
    }

    void App::RequestApplyMatrix(const mwb::MachineMatrix& matrix)
    {
        PostInvoke([this, matrix]() {
            SaveSettings([&](mwb::MwbSettings& s) {
                s.machineMatrixString = MatrixToSettings(matrix);
                s.matrixOneRow = matrix.oneRow;
                s.wrapMouse = matrix.circle;
            });
            {
                std::scoped_lock l(m_lock);
                m_matrix = matrix;
                PublishSnapshot();
            }
            m_net.SetMatrixNames(MatrixToSettings(matrix));
            BroadcastMatrix();
            m_net.UpdateClientSockets();
        });
    }

    void App::RequestSetEasyMouse(bool enabled)
    {
        PostInvoke([this, enabled]() {
            SaveSettings([enabled](mwb::MwbSettings& s) {
                if (!enabled)
                {
                    s.easyMouse = static_cast<int>(mwb::EasyMouseMode::Disable);
                }
                else if (s.easyMouse == static_cast<int>(mwb::EasyMouseMode::Disable))
                {
                    s.easyMouse = static_cast<int>(mwb::EasyMouseMode::Enable);
                }
            });
        });
    }

    void App::RequestSyncShortcutsFrom(const std::wstring& peerName)
    {
        PostInvoke([this, peerName]() {
            const auto peerId = m_net.IdForName(peerName);
            if (!peerId)
            {
                std::scoped_lock l(m_lock);
                m_shortcutSyncPeerId = 0;
                m_shortcutSyncStatus = ShortcutSyncStatus{ false, true, std::format(L"{} is not connected.", peerName) };
                return;
            }
            {
                std::scoped_lock l(m_lock);
                m_shortcutSyncPeerId = *peerId;
                m_shortcutSyncPeerName = peerName;
                m_shortcutSyncRequestedMs = NowMs();
                m_shortcutSyncStatus = ShortcutSyncStatus{ true, false, std::format(L"Syncing shortcuts from {}...", peerName) };
            }
            m_net.Send(MakePacket(mwb::PackageType::ShortcutsAsk, *peerId));
            Logger::info(L"MWB: requested PowerToys shortcuts from {} (id {})", peerName, *peerId);
        });
    }

    void App::RequestFirewallRule()
    {
        const std::wstring exe = ExePath();
        const std::wstring args = std::format(
            L"/c netsh advfirewall firewall delete rule dir=in name=all program=\"{0}\" & "
            L"netsh advfirewall firewall add rule name=\"PowerToys.MouseWithoutBorders\" dir=in action=allow program=\"{0}\" enable=yes remoteip=any profile=any protocol=tcp",
            exe);
        SHELLEXECUTEINFOW sei{};
        sei.cbSize = sizeof(sei);
        sei.fMask = SEE_MASK_NOASYNC;
        sei.lpVerb = L"runas";
        sei.lpFile = L"cmd.exe";
        sei.lpParameters = args.c_str();
        sei.nShow = SW_HIDE;
        if (!ShellExecuteExW(&sei))
        {
            Logger::warn("MWB: firewall rule elevation declined or failed: {}", GetLastError());
        }
    }

    // ---------------------------------------------------------------------------------------------
    // Switching
    // ---------------------------------------------------------------------------------------------

    void App::SwitchTo(uint32_t des, std::optional<Point> universalEntry)
    {
        std::scoped_lock l(m_switchLock);
        const auto snap = Snap();
        const uint32_t local = snap->localId;
        if (des == 0)
        {
            des = local;
        }
        const uint32_t old = m_desId.load();
        if (old == des)
        {
            return;
        }
        m_lastSwitchMs.store(NowMs());
        m_switchedSinceClipboard.store(true);

        // Leaving a remote: release modifiers there and hide its cursor.
        if (old != local && old != mwb::ID_ALL && old != 0)
        {
            for (const auto vk : m_keys.HeldModifiers())
            {
                SendKey(old, vk, mwb::LLKHF_UP_FLAG);
            }
            m_net.Send(MakePacket(mwb::PackageType::HideMouse, old));
        }

        m_desId.store(des);
        if (des == local)
        {
            const Rect desktop = VirtualDesktopRect();
            if (universalEntry)
            {
                const int32_t x = FromUniversal(universalEntry->x, desktop.left, desktop.Width());
                const int32_t y = FromUniversal(universalEntry->y, desktop.top, desktop.Height());
                SetCursorPos(x, y);
            }
            if (old != mwb::ID_ALL)
            {
                InjectKeyUps(m_keys.HeldModifiers());
            }
            MaybePullClipboard();
            Logger::info("MWB: local control");
        }
        else if (des != mwb::ID_ALL)
        {
            if (old == local || old == 0)
            {
                // Modifiers held while switching away (e.g. Ctrl+Alt of a switch shortcut) reached
                // the local system as key-downs; their key-ups will now be forwarded instead.
                InjectKeyUps(m_keys.HeldModifiers());
            }
            const Point entry = universalEntry.value_or(Point{ 32767, 32767 });
            m_virtualX.store(entry.x);
            m_virtualY.store(entry.y);
            const Rect primary = PrimaryScreenRect();
            const Point park = ParkingPoint(primary, false);
            SetCursorPos(park.x, park.y);
            m_net.Send(MakePacket(mwb::PackageType::MachineSwitched, des));
            // Place the remote cursor at the entry point right away.
            SendMouse(des, entry.x, entry.y, 0, mwb::WM_MOUSEMOVE_ID);
            Logger::info("MWB: controlling machine {}", des);
        }
        else
        {
            Logger::info("MWB: multiple mode (all PCs)");
        }
        if (m_hwnd != nullptr)
        {
            PostMessageW(m_hwnd, WM_APP_STATUS_CHANGED, 0, 0);
        }
    }

    void App::ParkLocalCursor(bool hideAtEdge)
    {
        const Point park = ParkingPoint(PrimaryScreenRect(), hideAtEdge);
        SetCursorPos(park.x, park.y);
    }

    void App::ReleaseInjectedKeys()
    {
        std::vector<uint8_t> held;
        {
            std::scoped_lock l(m_injectedLock);
            held = m_injectedKeys.HeldKeys();
            m_injectedKeys.Clear();
        }
        InjectKeyUps(held);
    }

    void App::ControlledEdgeCheck(const Point& pos, uint32_t controller)
    {
        const uint64_t now = NowMs();
        if (now - m_lastNextMachineMs.load() < static_cast<uint64_t>(mwb::NEXT_MACHINE_MIN_INTERVAL_MS))
        {
            return;
        }
        const auto snap = Snap();
        ModifierState mods;
        mods.ctrl = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
        mods.shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
        if (!EasyMouseAllows(snap->settings.easyMouse, mods))
        {
            return;
        }
        const Rect primary = PrimaryScreenRect();
        const auto dir = DetectEdge(pos, primary);
        if (!dir)
        {
            return;
        }
        if (snap->settings.blockMouseAtScreenCorners && IsNearCorner(pos, primary))
        {
            return;
        }
        const auto neighbour = mwb::NeighbourName(snap->matrix, snap->localName, *dir);
        if (!neighbour)
        {
            return;
        }
        std::optional<uint32_t> target = ResolveMachineId(*neighbour);
        if (!target)
        {
            std::scoped_lock l(m_lock);
            target = m_pool.ResolveId(*neighbour);
        }
        if (!target || *target == snap->localId)
        {
            return;
        }
        const Point entry = EntryPointUniversal(*dir, ToUniversal(pos.x, primary.left, primary.Width()), ToUniversal(pos.y, primary.top, primary.Height()));
        auto p = MakePacket(mwb::PackageType::NextMachine, controller);
        p.SetMouse(entry.x, entry.y, static_cast<int32_t>(*target), 0);
        m_lastNextMachineMs.store(now);
        m_net.Send(p);
    }

    // ---------------------------------------------------------------------------------------------
    // Input capture (hook thread)
    // ---------------------------------------------------------------------------------------------

    ModifierState App::Modifiers() const noexcept
    {
        return ModifierState{ m_keys.Win(), m_keys.Ctrl(), m_keys.Alt(), m_keys.Shift() };
    }

    void App::SendMouse(uint32_t des, int32_t x, int32_t y, int32_t wheel, int32_t message)
    {
        auto p = MakePacket(mwb::PackageType::Mouse, des);
        p.SetMouse(x, y, wheel, message);
        m_net.Send(p);
    }

    void App::SendKey(uint32_t des, uint32_t vk, int32_t flags)
    {
        auto p = MakePacket(mwb::PackageType::Keyboard, des);
        p.SetKeyboard(static_cast<int32_t>(vk), flags);
        m_net.Send(p);
    }

    bool App::TryEdgeSwitch(const Point& pt, const Snapshot& snap)
    {
        if (!EasyMouseAllows(snap.settings.easyMouse, Modifiers()))
        {
            return false;
        }
        const uint64_t now = NowMs();
        if (now - m_lastSwitchMs.load() < static_cast<uint64_t>(mwb::NEXT_MACHINE_MIN_INTERVAL_MS))
        {
            return false;
        }
        const Rect desktop = VirtualDesktopRect();
        const auto dir = DetectEdge(pt, desktop);
        if (!dir)
        {
            return false;
        }
        if (snap.settings.blockMouseAtScreenCorners && IsNearCorner(pt, desktop))
        {
            return false;
        }
        const auto neighbour = mwb::NeighbourName(snap.matrix, snap.localName, *dir);
        if (!neighbour || mwb::EqualsIgnoreCase(*neighbour, snap.localName))
        {
            return false;
        }
        const auto id = m_net.IdForName(*neighbour);
        if (!id)
        {
            return false;
        }
        if (snap.settings.disableEasyMouseWhenForegroundWindowIsFullscreen &&
            ForegroundIsBlockingFullscreen(snap.settings.easyMouseFullscreenSwitchBlockExcludedApps))
        {
            return false;
        }
        const Rect primary = PrimaryScreenRect();
        const Point entry = EntryPointUniversal(*dir, ToUniversal(pt.x, primary.left, primary.Width()), ToUniversal(pt.y, primary.top, primary.Height()));
        SwitchTo(*id, entry);
        return true;
    }

    bool App::OnMouseHook(WPARAM message, const MSLLHOOKSTRUCT& data)
    {
        const bool injected = (data.flags & LLMHF_INJECTED) != 0;
        if (!injected)
        {
            m_lastRealInputMs.store(NowMs());
        }
        const auto snap = Snap();
        const uint32_t local = snap->localId;
        const uint32_t des = m_desId.load();
        const int32_t msg = static_cast<int32_t>(message);
        const Point pt{ data.pt.x, data.pt.y };

        int32_t wheel = 0;
        if (msg == mwb::WM_MOUSEWHEEL_ID || msg == mwb::WM_MOUSEHWHEEL_ID)
        {
            wheel = static_cast<int16_t>(HIWORD(data.mouseData));
        }
        else if (msg == mwb::WM_XBUTTONDOWN_ID || msg == mwb::WM_XBUTTONUP_ID)
        {
            wheel = static_cast<int32_t>(data.mouseData);
        }

        if (des == local || des == 0)
        {
            if (msg == mwb::WM_MOUSEMOVE_ID && m_net.IsRunning())
            {
                return TryEdgeSwitch(pt, *snap);
            }
            return false;
        }

        const Rect primary = PrimaryScreenRect();
        if (des == mwb::ID_ALL)
        {
            if (snap->settings.moveMouseRelatively)
            {
                const auto [rx, ry] = mwb::EncodeRelative(0, 0);
                SendMouse(mwb::ID_ALL, rx, ry, wheel, msg);
            }
            else
            {
                SendMouse(mwb::ID_ALL, ToUniversal(pt.x, primary.left, primary.Width()), ToUniversal(pt.y, primary.top, primary.Height()), wheel, msg);
            }
            return false;
        }

        // Controlling a remote machine: swallow and forward.
        const Point park = ParkingPoint(primary, false);
        if (msg == mwb::WM_MOUSEMOVE_ID)
        {
            const int32_t dx = pt.x - park.x;
            const int32_t dy = pt.y - park.y;
            if (dx == 0 && dy == 0)
            {
                return true;
            }
            if (snap->settings.moveMouseRelatively)
            {
                const auto [rx, ry] = mwb::EncodeRelative(dx, dy);
                SendMouse(des, rx, ry, 0, msg);
            }
            else
            {
                const int32_t vx = ClampUniversal(m_virtualX.load() + PixelDeltaToUniversal(dx, primary.Width()));
                const int32_t vy = ClampUniversal(m_virtualY.load() + PixelDeltaToUniversal(dy, primary.Height()));
                m_virtualX.store(vx);
                m_virtualY.store(vy);
                SendMouse(des, vx, vy, 0, msg);
            }
            return true;
        }
        if (snap->settings.moveMouseRelatively)
        {
            const auto [rx, ry] = mwb::EncodeRelative(0, 0);
            SendMouse(des, rx, ry, wheel, msg);
        }
        else
        {
            SendMouse(des, m_virtualX.load(), m_virtualY.load(), wheel, msg);
        }
        return true;
    }

    bool App::OnKeyboardHook(WPARAM message, const KBDLLHOOKSTRUCT& data)
    {
        const bool down = message == WM_KEYDOWN || message == WM_SYSKEYDOWN;
        const uint32_t vk = data.vkCode;
        const bool wasDown = m_keys.IsDown(vk);
        m_keys.Update(vk, down);
        if ((data.flags & LLKHF_INJECTED) == 0)
        {
            m_lastRealInputMs.store(NowMs());
        }

        const auto snap = Snap();
        const uint32_t local = snap->localId;
        const auto mods = Modifiers();

        if (down && !wasDown)
        {
            const auto& s = snap->settings;
            if (HotkeyMatches(s.switch2AllPCShortcut, vk, mods))
            {
                SwitchTo(m_desId.load() == mwb::ID_ALL ? local : mwb::ID_ALL, std::nullopt);
                return true;
            }
            if (HotkeyMatches(s.cycleMachineShortcut, vk, mods))
            {
                const auto peers = m_net.Peers();
                std::vector<std::pair<std::wstring, uint32_t>> connected;
                connected.reserve(peers.size());
                for (const auto& peer : peers)
                {
                    connected.emplace_back(peer.name, peer.id);
                }
                if (const auto target = NextCycleMachineTarget(snap->matrix, snap->localName, local, m_desId.load(), connected))
                {
                    SwitchTo(*target, std::nullopt);
                }
                return true;
            }
            if (HotkeyMatches(s.toggleEasyMouseShortcut, vk, mods) && (s.easyMouse == 0 || s.easyMouse == 1))
            {
                PostInvoke([this]() { ToggleEasyMouse(true); });
                return true;
            }
            if (HotkeyMatches(s.lockMachineShortcut, vk, mods))
            {
                const uint64_t now = NowMs();
                const uint64_t last = m_lastLockPressMs.exchange(now);
                if (last != 0 && now - last < kLockDoublePressMs)
                {
                    m_lastLockPressMs.store(0);
                    PostInvoke([this]() { LockAll(); });
                }
                else
                {
                    const uint32_t des = m_desId.load();
                    if (des != local && des != 0)
                    {
                        SendKey(des, vk, static_cast<int32_t>(data.flags));
                    }
                }
                return true;
            }
            if (HotkeyMatches(s.reconnectShortcut, vk, mods))
            {
                PostInvoke([this]() {
                    m_tray.ShowBalloon(kAppTitle, L"Reconnecting...");
                    RestartNetwork();
                });
                return true;
            }
            if (const auto slot = SwitchMachineSlot(s.switchMachineShortcuts, vk, mods))
            {
                const auto& name = snap->matrix.slots[*slot];
                if (!name.empty())
                {
                    if (mwb::EqualsIgnoreCase(name, snap->localName))
                    {
                        SwitchTo(local, std::nullopt);
                        return true;
                    }
                    if (const auto id = m_net.IdForName(name))
                    {
                        SwitchTo(*id, std::nullopt);
                        return true;
                    }
                }
            }
        }

        const uint32_t des = m_desId.load();
        if (des == local || des == 0)
        {
            return false;
        }
        SendKey(des, vk, static_cast<int32_t>(data.flags));
        return des != mwb::ID_ALL;
    }
}
