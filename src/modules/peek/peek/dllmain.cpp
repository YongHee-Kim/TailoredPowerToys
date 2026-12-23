#include "pch.h"
#include "trace.h"

#include <common/SettingsAPI/settings_objects.h>
#include <common/interop/shared_constants.h>
#include <common/logger/logger.h>
#include <common/utils/elevation.h>
#include <common/utils/logger_helper.h>
#include <common/utils/process_path.h>
#include <common/utils/winapi_error.h>
#include <interface/powertoy_module_interface.h>

#include <atomic>
#include <cmath>
#include <filesystem>
#include <format>

extern "C" IMAGE_DOS_HEADER __ImageBase;

using Microsoft::WRL::ComPtr;

BOOL APIENTRY DllMain(HMODULE /*hModule*/, DWORD ul_reason_for_call, LPVOID /*lpReserved*/)
{
    switch (ul_reason_for_call)
    {
    case DLL_PROCESS_ATTACH:
        Trace::RegisterProvider();
        break;
    case DLL_THREAD_ATTACH:
    case DLL_THREAD_DETACH:
        break;
    case DLL_PROCESS_DETACH:
        Trace::UnregisterProvider();
        break;
    }
    return TRUE;
}

class Peek;

namespace
{
    constexpr wchar_t JSON_KEY_PROPERTIES[] = L"properties";
    constexpr wchar_t JSON_KEY_WIN[] = L"win";
    constexpr wchar_t JSON_KEY_ALT[] = L"alt";
    constexpr wchar_t JSON_KEY_CTRL[] = L"ctrl";
    constexpr wchar_t JSON_KEY_SHIFT[] = L"shift";
    constexpr wchar_t JSON_KEY_CODE[] = L"code";
    constexpr wchar_t JSON_KEY_ACTIVATION_SHORTCUT[] = L"ActivationShortcut";
    constexpr wchar_t JSON_KEY_ALWAYS_RUN_NOT_ELEVATED[] = L"AlwaysRunNotElevated";
    constexpr wchar_t JSON_KEY_ENABLE_SPACE_TO_ACTIVATE[] = L"EnableSpaceToActivate";
    constexpr wchar_t kPeekExeName[] = L"PowerToys.Peek.UI.exe";

    std::atomic_bool g_foregroundHookActive{ false };
    std::atomic_bool g_foregroundEligible{ false };
    HWINEVENTHOOK g_foregroundHook = nullptr;
    constexpr DWORD FOREGROUND_DEBOUNCE_MS = 40;
    HANDLE g_foregroundDebounceTimer = nullptr;
    std::atomic<DWORD> g_foregroundLastScheduleTick{ 0 };
    Peek* g_instance = nullptr;

    const wchar_t* MODULE_NAME = L"Peek";
    const wchar_t* MODULE_DESC = L"Preview selected File Explorer items instantaneously.";

    bool TryReadBoolProp(const winrt::Windows::Data::Json::JsonObject& props, const wchar_t* key, bool& out)
    {
        using winrt::Windows::Data::Json::JsonValueType;
        if (!props.HasKey(key))
        {
            return false;
        }
        auto val = props.GetNamedValue(key);
        if (val.ValueType() == JsonValueType::Object)
        {
            auto obj = val.GetObjectW();
            if (obj.HasKey(L"value"))
            {
                val = obj.GetNamedValue(L"value");
            }
        }
        if (val.ValueType() == JsonValueType::Boolean)
        {
            out = val.GetBoolean();
            return true;
        }
        return false;
    }

    bool TryReadHotkeyProp(const winrt::Windows::Data::Json::JsonObject& props, const wchar_t* key, PowertoyModuleIface::Hotkey& out)
    {
        using winrt::Windows::Data::Json::JsonValueType;
        if (!props.HasKey(key))
        {
            return false;
        }
        auto val = props.GetNamedValue(key);
        if (val.ValueType() != JsonValueType::Object)
        {
            return false;
        }
        auto obj = val.GetObjectW();
        if (!obj.HasKey(JSON_KEY_CODE) && obj.HasKey(L"value") && obj.GetNamedValue(L"value").ValueType() == JsonValueType::Object)
        {
            obj = obj.GetNamedObject(L"value");
        }
        if (!obj.HasKey(JSON_KEY_CODE))
        {
            return false;
        }
        const auto codeVal = obj.GetNamedValue(JSON_KEY_CODE);
        if (codeVal.ValueType() != JsonValueType::Number)
        {
            return false;
        }
        const double code = codeVal.GetNumber();
        if (!std::isfinite(code) || code < 0.0 || code > 255.0)
        {
            return false;
        }
        PowertoyModuleIface::Hotkey parsed{};
        auto readBool = [&obj](const wchar_t* name, bool& dst) {
            if (obj.HasKey(name) && obj.GetNamedValue(name).ValueType() == JsonValueType::Boolean)
            {
                dst = obj.GetNamedBoolean(name);
            }
        };
        readBool(JSON_KEY_WIN, parsed.win);
        readBool(JSON_KEY_CTRL, parsed.ctrl);
        readBool(JSON_KEY_ALT, parsed.alt);
        readBool(JSON_KEY_SHIFT, parsed.shift);
        parsed.key = static_cast<unsigned char>(code);
        parsed.isShown = (parsed.key != 0);
        out = parsed;
        return true;
    }
}

class Peek final : public PowertoyModuleIface
{
private:
    bool m_enabled = false;
    Hotkey m_hotkey{};
    bool m_alwaysRunNotElevated = true;
    bool m_enableSpaceToActivate = false;

    wil::unique_process_handle m_hProcess;
    DWORD m_processPid = 0;

    wil::unique_event_nothrow m_hInvokeEvent;
    wil::unique_event_nothrow m_hTerminateEvent;

    void set_default_key_settings()
    {
        // Aligned with Settings UI v2 ModuleCatalog: Ctrl+Space.
        m_hotkey = {};
        m_hotkey.win = false;
        m_hotkey.alt = false;
        m_hotkey.shift = false;
        m_hotkey.ctrl = true;
        m_hotkey.key = VK_SPACE;
        m_hotkey.isShown = true;
    }

    void init_settings()
    {
        set_default_key_settings();
        try
        {
            PowerToysSettings::PowerToyValues settings = PowerToysSettings::PowerToyValues::load_from_settings_file(Peek::get_name());
            parse_settings(settings);
        }
        catch (const std::exception&)
        {
            // Keep Ctrl+Space default on missing/invalid settings.
        }
    }

    void parse_settings(PowerToysSettings::PowerToyValues& settings)
    {
        set_default_key_settings();
        m_alwaysRunNotElevated = true;
        m_enableSpaceToActivate = false;

        auto root = settings.get_raw_json();
        if (root.GetView().Size() && root.HasKey(JSON_KEY_PROPERTIES))
        {
            auto props = root.GetNamedObject(JSON_KEY_PROPERTIES);
            bool hasHotkey = TryReadHotkeyProp(props, JSON_KEY_ACTIVATION_SHORTCUT, m_hotkey);
            TryReadBoolProp(props, JSON_KEY_ALWAYS_RUN_NOT_ELEVATED, m_alwaysRunNotElevated);
            TryReadBoolProp(props, JSON_KEY_ENABLE_SPACE_TO_ACTIVATE, m_enableSpaceToActivate);

            if (m_enableSpaceToActivate)
            {
                m_hotkey = { false, false, false, false, VK_SPACE, true };
            }
            else if (!hasHotkey)
            {
                set_default_key_settings();
            }
        }
        else
        {
            Logger::info("Peek settings are empty - defaulting to Ctrl+Space");
        }

        manage_space_mode_hook();
        Trace::SpaceModeEnabled(m_enableSpaceToActivate);
    }

public:
    void recompute_space_mode_eligibility()
    {
        if (!m_enableSpaceToActivate)
        {
            g_foregroundEligible.store(false, std::memory_order_relaxed);
            return;
        }
        const bool eligible = is_peek_or_explorer_or_desktop_window_focused();
        g_foregroundEligible.store(eligible, std::memory_order_relaxed);
    }

private:
    static void CALLBACK ForegroundDebounceTimerProc(PVOID /*param*/, BOOLEAN /*fired*/)
    {
        if (!g_instance || !g_foregroundHookActive.load(std::memory_order_relaxed))
        {
            return;
        }
        g_instance->recompute_space_mode_eligibility();
    }

    static void CALLBACK ForegroundWinEventProc(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD)
    {
        if (!g_foregroundHookActive.load(std::memory_order_relaxed) || !g_instance)
        {
            return;
        }
        const DWORD now = GetTickCount();
        const DWORD last = g_foregroundLastScheduleTick.load(std::memory_order_relaxed);
        if (!g_foregroundDebounceTimer || (now - last) >= FOREGROUND_DEBOUNCE_MS || now < last)
        {
            if (g_foregroundDebounceTimer)
            {
                DeleteTimerQueueTimer(nullptr, g_foregroundDebounceTimer, INVALID_HANDLE_VALUE);
                g_foregroundDebounceTimer = nullptr;
            }
            if (CreateTimerQueueTimer(&g_foregroundDebounceTimer, nullptr, ForegroundDebounceTimerProc, nullptr, FOREGROUND_DEBOUNCE_MS, 0, WT_EXECUTEDEFAULT))
            {
                g_foregroundLastScheduleTick.store(now, std::memory_order_relaxed);
            }
            else
            {
                g_instance->recompute_space_mode_eligibility();
            }
        }
    }

    void install_foreground_hook()
    {
        if (g_foregroundHook || !m_enableSpaceToActivate)
        {
            return;
        }
        g_instance = this;
        g_foregroundHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, ForegroundWinEventProc, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        if (g_foregroundHook)
        {
            g_foregroundHookActive.store(true, std::memory_order_relaxed);
            recompute_space_mode_eligibility();
        }
    }

    void uninstall_foreground_hook()
    {
        if (g_foregroundHook)
        {
            UnhookWinEvent(g_foregroundHook);
            g_foregroundHook = nullptr;
        }
        if (g_foregroundDebounceTimer)
        {
            DeleteTimerQueueTimer(nullptr, g_foregroundDebounceTimer, INVALID_HANDLE_VALUE);
            g_foregroundDebounceTimer = nullptr;
        }
        g_foregroundLastScheduleTick.store(0, std::memory_order_relaxed);
        g_foregroundHookActive.store(false, std::memory_order_relaxed);
        g_foregroundEligible.store(false, std::memory_order_relaxed);
        g_instance = nullptr;
    }

    void manage_space_mode_hook()
    {
        if (m_enableSpaceToActivate && m_enabled)
        {
            install_foreground_hook();
        }
        else
        {
            uninstall_foreground_hook();
        }
    }

    static bool is_desktop_window(HWND windowHandle)
    {
        wchar_t className[MAX_PATH]{};
        if (GetClassNameW(windowHandle, className, MAX_PATH) == 0)
        {
            return false;
        }
        if (wcsncmp(className, L"Progman", MAX_PATH) != 0 && wcsncmp(className, L"WorkerW", MAX_PATH) != 0)
        {
            return false;
        }
        return FindWindowExW(windowHandle, nullptr, L"SHELLDLL_DefView", nullptr) != nullptr;
    }

    static bool is_explorer_window(HWND windowHandle)
    {
        // Fast class check before touching COM IShellWindows.
        wchar_t className[64]{};
        if (GetClassNameW(windowHandle, className, ARRAYSIZE(className)) == 0)
        {
            return false;
        }
        if (wcscmp(className, L"CabinetWClass") != 0 && wcscmp(className, L"ExploreWClass") != 0)
        {
            return false;
        }

        ComPtr<IShellWindows> shellWindows;
        if (FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&shellWindows))) || !shellWindows)
        {
            return true;
        }

        ComPtr<IUnknown> enumUnk;
        if (FAILED(shellWindows->_NewEnum(&enumUnk)) || !enumUnk)
        {
            return true;
        }

        ComPtr<IEnumVARIANT> enumVar;
        if (FAILED(enumUnk.As(&enumVar)) || !enumVar)
        {
            return true;
        }

        wil::unique_variant item;
        while (enumVar->Next(1, &item, nullptr) == S_OK)
        {
            if (item.vt == VT_DISPATCH && item.pdispVal != nullptr)
            {
                ComPtr<IWebBrowserApp> app;
                if (SUCCEEDED(item.pdispVal->QueryInterface(IID_PPV_ARGS(&app))) && app)
                {
                    SHANDLE_PTR hwndPtr = 0;
                    if (SUCCEEDED(app->get_HWND(&hwndPtr)) && reinterpret_cast<HWND>(hwndPtr) == windowHandle)
                    {
                        return true;
                    }
                }
            }
            item.reset();
        }
        return false;
    }

    bool is_peek_or_explorer_or_desktop_window_focused() const
    {
        const HWND fg = GetForegroundWindow();
        if (fg == nullptr)
        {
            return false;
        }
        DWORD pid = 0;
        if (GetWindowThreadProcessId(fg, &pid) != 0 && m_processPid != 0 && pid == m_processPid)
        {
            return true;
        }
        if (is_desktop_window(fg))
        {
            return true;
        }
        return is_explorer_window(fg);
    }

    bool is_viewer_running() const noexcept
    {
        return m_hProcess && WaitForSingleObject(m_hProcess.get(), 0) == WAIT_TIMEOUT;
    }

    void launch_process()
    {
        const std::wstring moduleFolder = get_module_folderpath(reinterpret_cast<HMODULE>(&__ImageBase));
        if (moduleFolder.empty())
        {
            Logger::error(L"Peek: failed to resolve module folder");
            return;
        }
        const std::wstring exePath = (std::filesystem::path(moduleFolder) / kPeekExeName).wstring();
        const std::wstring args = std::format(L"--runner-pid {}", GetCurrentProcessId());

        if (m_alwaysRunNotElevated && is_process_elevated(false))
        {
            auto info = RunNonElevatedFailsafe(exePath, args, moduleFolder, PROCESS_QUERY_INFORMATION | SYNCHRONIZE | PROCESS_TERMINATE);
            if (info.has_value())
            {
                m_processPid = info->processID;
                m_hProcess.reset(info->processHandle.release());
                return;
            }
            Logger::warn(L"Peek: non-elevated launch failed; falling back to direct CreateProcessW");
        }

        std::wstring cmdLine = std::format(L"\"{}\" {}", exePath, args);
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(exePath.c_str(), cmdLine.data(), nullptr, nullptr, FALSE, 0, nullptr, moduleFolder.c_str(), &si, &pi))
        {
            Logger::error(L"Peek: CreateProcessW failed for {}: {}", exePath, get_last_error_or_default(GetLastError()));
            return;
        }
        if (pi.hThread)
        {
            CloseHandle(pi.hThread);
        }
        m_processPid = pi.dwProcessId;
        m_hProcess.reset(pi.hProcess);
    }

    void terminate_process() noexcept
    {
        if (m_hTerminateEvent)
        {
            SetEvent(m_hTerminateEvent.get());
        }
        if (m_hProcess)
        {
            const DWORD res = WaitForSingleObject(m_hProcess.get(), 1500);
            if (res != WAIT_OBJECT_0)
            {
                TerminateProcess(m_hProcess.get(), 0);
                WaitForSingleObject(m_hProcess.get(), 500);
            }
            m_hProcess.reset();
        }
        m_processPid = 0;
    }

public:
    Peek()
    {
        LoggerHelpers::init_logger(MODULE_NAME, L"ModuleInterface", "peek");
        m_hInvokeEvent.reset(CreateEventW(nullptr, FALSE, FALSE, CommonSharedConstants::SHOW_PEEK_SHARED_EVENT));
        m_hTerminateEvent.reset(CreateEventW(nullptr, FALSE, FALSE, CommonSharedConstants::TERMINATE_PEEK_SHARED_EVENT));
        init_settings();
    }

    void destroy() override
    {
        uninstall_foreground_hook();
        terminate_process();
        delete this;
    }

    const wchar_t* get_name() override
    {
        return MODULE_NAME;
    }

    const wchar_t* get_key() override
    {
        return MODULE_NAME;
    }

    powertoys_gpo::gpo_rule_configured_t gpo_policy_enabled_configuration() override
    {
        return powertoys_gpo::getConfiguredPeekEnabledValue();
    }

    bool get_config(wchar_t* buffer, int* buffer_size) override
    {
        HINSTANCE hinstance = reinterpret_cast<HINSTANCE>(&__ImageBase);
        PowerToysSettings::Settings settings(hinstance, get_name());
        settings.set_description(MODULE_DESC);
        return settings.serialize_to_buffer(buffer, buffer_size);
    }

    void call_custom_action(const wchar_t* /*action*/) override
    {
    }

    void set_config(const wchar_t* config) override
    {
        try
        {
            PowerToysSettings::PowerToyValues values = PowerToysSettings::PowerToyValues::from_json_string(config, get_key());
            parse_settings(values);
            values.save_to_settings_file();
        }
        catch (const std::exception&)
        {
            // Ignore malformed JSON.
        }
    }

    void enable() override
    {
        m_enabled = true;
        Trace::EnablePeek(true);
        if (m_hTerminateEvent)
        {
            ResetEvent(m_hTerminateEvent.get());
        }
        if (!is_viewer_running())
        {
            launch_process();
        }
        manage_space_mode_hook();
    }

    void disable() override
    {
        m_enabled = false;
        Trace::EnablePeek(false);
        uninstall_foreground_hook();
        terminate_process();
    }

    bool is_enabled() override
    {
        return m_enabled;
    }

    bool is_enabled_by_default() const override
    {
        return true;
    }

    size_t get_hotkeys(Hotkey* hotkeys, size_t buffer_size) override
    {
        if (m_hotkey.key == 0)
        {
            return 0;
        }
        if (hotkeys && buffer_size >= 1)
        {
            hotkeys[0] = m_hotkey;
        }
        return 1;
    }

    bool on_hotkey(size_t /*hotkeyId*/) override
    {
        if (!m_enabled)
        {
            return false;
        }
        const bool spaceMode = m_enableSpaceToActivate && !(m_hotkey.win || m_hotkey.alt || m_hotkey.shift || m_hotkey.ctrl) && m_hotkey.key == VK_SPACE;
        const bool eligible = (spaceMode && g_foregroundHookActive.load(std::memory_order_relaxed))
            ? g_foregroundEligible.load(std::memory_order_relaxed)
            : is_peek_or_explorer_or_desktop_window_focused();

        if (!eligible)
        {
            return false;
        }

        if (!is_viewer_running())
        {
            if (m_hTerminateEvent)
            {
                ResetEvent(m_hTerminateEvent.get());
            }
            launch_process();
        }
        if (m_hInvokeEvent)
        {
            SetEvent(m_hInvokeEvent.get());
        }
        Trace::PeekInvoked();
        return !spaceMode;
    }
};

extern "C" __declspec(dllexport) PowertoyModuleIface* __cdecl powertoy_create()
{
    return new Peek();
}
