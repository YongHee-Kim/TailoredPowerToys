#include "pch.h"
#include <interface/powertoy_module_interface.h>
#include <common/SettingsAPI/settings_objects.h>
#include <common/utils/json.h>
#include "trace.h"

#include <common/logger/logger.h>
#include <common/SettingsAPI/settings_helpers.h>

#include <common/utils/process_path.h>
#include <common/utils/resources.h>
#include <common/utils/winapi_error.h>
#include <common/utils/processApi.h>
#include <common/utils/logger_helper.h>

#include <array>
#include <format>

// Tailored Mouse Without Borders module interface.
//
// Deferred in Phase 5 (see docs/specs/mouse-without-borders-runtime.md):
//  - Service mode (UseService, SYSTEM service "PowerToys.MWB.Service",
//    PowerToys.MouseWithoutBordersService.exe) is NOT supported. The runtime always runs
//    as an interactive user-session process. The only remaining service code is the
//    best-effort "uninstall_service" custom action that removes a stale stock service.
//  - Drag & drop, remote screen capture, the original WinForms UI and telemetry upload.
//
// Lifetime contract with PowerToys.MouseWithoutBorders.exe:
//  - Launched as "<module folder>\PowerToys.MouseWithoutBorders.exe <runnerPid>".
//  - Graceful exit is requested by signalling the manual-reset named event
//    "Local\PowerToys_MWB_Exit_<runnerPid>" (created here before launch).
//  - Settings changes are picked up by the runtime watching settings.json.

HINSTANCE g_hInst_MouseWithoutBorders = 0;

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID /*lpReserved*/)
{
    switch (ul_reason_for_call)
    {
    case DLL_PROCESS_ATTACH:
        g_hInst_MouseWithoutBorders = hModule;
        Trace::MouseWithoutBorders::RegisterProvider();
        break;
    case DLL_THREAD_ATTACH:
    case DLL_THREAD_DETACH:
        break;
    case DLL_PROCESS_DETACH:
        Trace::MouseWithoutBorders::UnregisterProvider();
        break;
    }
    return TRUE;
}

namespace
{
    const wchar_t* MODULE_NAME = L"MouseWithoutBorders";
    const wchar_t* MODULE_DESC = L"A module to move your mouse across computers.";
    constexpr wchar_t kStaleServiceName[] = L"PowerToys.MWB.Service";
    constexpr wchar_t kExecutableName[] = L"PowerToys.MouseWithoutBorders.exe";
    constexpr wchar_t kExitEventPrefix[] = L"Local\\PowerToys_MWB_Exit_";
    constexpr DWORD kGracefulExitTimeoutMs = 3000;
    constexpr DWORD kPostTerminateWaitMs = 1000;

    struct HotkeyDefault
    {
        const wchar_t* name;
        PowertoyModuleIface::Hotkey hotkey;
    };

    // Order [0..3] is part of the contract: ToggleEasyMouse, LockMachine, Switch2AllPC, Reconnect.
    // Hotkey field order is { win, ctrl, shift, alt, key }.
    constexpr std::array<HotkeyDefault, 9> kHotkeyDefaults{ {
        { L"ToggleEasyMouseShortcut", { true, true, false, true, 'E' } },
        { L"LockMachineShortcut", { true, true, false, true, 'L' } },
        { L"Switch2AllPCShortcut", { false, false, false, false, 0 } },
        { L"ReconnectShortcut", { true, true, false, true, 'R' } },
        { L"SwitchToMachine1Shortcut", { false, true, false, true, 0x70 } },
        { L"SwitchToMachine2Shortcut", { false, true, false, true, 0x71 } },
        { L"SwitchToMachine3Shortcut", { false, true, false, true, 0x72 } },
        { L"SwitchToMachine4Shortcut", { false, true, false, true, 0x73 } },
        { L"CycleMachineShortcut", { false, false, false, false, 0 } },
    } };

    PowertoyModuleIface::Hotkey parse_hotkey(const json::JsonObject& properties, const HotkeyDefault& def) noexcept
    {
        try
        {
            if (!json::has(properties, def.name, json::JsonValueType::Object))
            {
                return def.hotkey;
            }

            auto obj = properties.GetNamedObject(def.name);
            // Tolerate the generic { "value": { ... } } property wrapper.
            if (!json::has(obj, L"code", json::JsonValueType::Number) && json::has(obj, L"value", json::JsonValueType::Object))
            {
                obj = obj.GetNamedObject(L"value");
            }

            if (!json::has(obj, L"win", json::JsonValueType::Boolean) ||
                !json::has(obj, L"ctrl", json::JsonValueType::Boolean) ||
                !json::has(obj, L"alt", json::JsonValueType::Boolean) ||
                !json::has(obj, L"shift", json::JsonValueType::Boolean) ||
                !json::has(obj, L"code", json::JsonValueType::Number))
            {
                return def.hotkey;
            }

            const double code = obj.GetNamedNumber(L"code");
            if (!(code >= 0.0 && code <= 255.0))
            {
                return def.hotkey;
            }

            PowertoyModuleIface::Hotkey result{};
            result.win = obj.GetNamedBoolean(L"win");
            result.ctrl = obj.GetNamedBoolean(L"ctrl");
            result.alt = obj.GetNamedBoolean(L"alt");
            result.shift = obj.GetNamedBoolean(L"shift");
            result.key = static_cast<unsigned char>(code);
            return result;
        }
        catch (...)
        {
            return def.hotkey;
        }
    }
}

class MouseWithoutBorders : public PowertoyModuleIface
{
    std::wstring app_name;
    std::wstring app_key;

private:
    bool m_enabled = false;
    wil::unique_process_handle m_hProcess;
    wil::unique_event_nothrow m_exitEvent;

    bool is_enabled_by_default() const override
    {
        // MWB opens network ports; it must be explicitly opted in.
        return false;
    }

    bool is_process_running() const noexcept
    {
        return m_hProcess && WaitForSingleObject(m_hProcess.get(), 0) == WAIT_TIMEOUT;
    }

    bool ensure_exit_event() noexcept
    {
        if (m_exitEvent)
        {
            return true;
        }

        const auto name = std::format(L"{}{}", kExitEventPrefix, GetCurrentProcessId());
        m_exitEvent.reset(CreateEventW(nullptr, TRUE, FALSE, name.c_str()));
        if (!m_exitEvent)
        {
            Logger::error(L"Failed to create MWB exit event '{}': {}", name, get_last_error_or_default(GetLastError()));
            return false;
        }
        return true;
    }

    void launch_process()
    {
        if (is_process_running())
        {
            Logger::trace(L"PowerToys MouseWithoutBorders process is already running");
            return;
        }
        m_hProcess.reset();

        if (!ensure_exit_event())
        {
            return;
        }
        ResetEvent(m_exitEvent.get());

        const std::wstring moduleFolder = get_module_folderpath(g_hInst_MouseWithoutBorders);
        if (moduleFolder.empty())
        {
            Logger::error(L"Failed to resolve MouseWithoutBorders module folder");
            return;
        }

        const std::wstring exePath = (std::filesystem::path(moduleFolder) / kExecutableName).wstring();
        std::wstring commandLine = std::format(L"\"{}\" {}", exePath, GetCurrentProcessId());

        Logger::trace(L"Launching PowerToys MouseWithoutBorders process: {}", commandLine);

        STARTUPINFOW info{};
        info.cb = sizeof(info);
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(exePath.c_str(), commandLine.data(), nullptr, nullptr, FALSE, 0, nullptr, moduleFolder.c_str(), &info, &pi))
        {
            Logger::error(L"PowerToys MouseWithoutBorders failed to start: {}", get_last_error_or_default(GetLastError()));
            return;
        }

        if (pi.hThread)
        {
            CloseHandle(pi.hThread);
        }
        m_hProcess.reset(pi.hProcess);

        Trace::MouseWithoutBorders::Activate();
    }

    // Graceful stop of the process we launched: signal exit event, wait, then terminate.
    void stop_process() noexcept
    {
        if (m_exitEvent)
        {
            SetEvent(m_exitEvent.get());
            Logger::trace(L"Signaled exit event for PowerToys MouseWithoutBorders.");
        }

        if (m_hProcess)
        {
            const DWORD waitResult = WaitForSingleObject(m_hProcess.get(), kGracefulExitTimeoutMs);
            if (waitResult != WAIT_OBJECT_0)
            {
                Logger::warn(L"MouseWithoutBorders did not exit within {} ms (result={}); terminating", kGracefulExitTimeoutMs, waitResult);
                TerminateProcess(m_hProcess.get(), 1);
                WaitForSingleObject(m_hProcess.get(), kPostTerminateWaitMs);
            }
            m_hProcess.reset();
        }
    }

    static void shutdown_stray_process(HANDLE handle) noexcept
    {
        auto cb = [](HWND hwnd, LPARAM lParam) -> BOOL {
            DWORD processId = 0;
            GetWindowThreadProcessId(hwnd, &processId);
            if (processId == static_cast<DWORD>(lParam))
            {
                PostMessageW(hwnd, WM_CLOSE, 0, 0);
            }
            return TRUE;
        };

        EnumWindows(cb, static_cast<LPARAM>(GetProcessId(handle)));

        if (WaitForSingleObject(handle, kGracefulExitTimeoutMs) != WAIT_OBJECT_0)
        {
            TerminateProcess(handle, 0);
        }
    }

    // Stops our own process gracefully, then cleans up any stray instances (e.g. older launches).
    void shutdown_processes() noexcept
    {
        stop_process();

        try
        {
            constexpr std::array<std::wstring_view, 2> names{ L"PowerToys.MouseWithoutBorders.exe",
                                                              L"PowerToys.MouseWithoutBordersHelper.exe" };
            for (const auto name : names)
            {
                const auto apps = getProcessHandlesByName(name, PROCESS_TERMINATE | SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION);
                for (const auto& app : apps)
                {
                    shutdown_stray_process(app.get());
                }
            }
        }
        catch (...)
        {
            Logger::warn(L"Failed to enumerate stray MouseWithoutBorders processes");
        }
    }

    // Best-effort removal of a stale stock "PowerToys.MWB.Service". No elevation is requested.
    static void uninstall_stale_service() noexcept
    {
        wil::unique_schandle scm{ OpenSCManagerW(nullptr, SERVICES_ACTIVE_DATABASE, SC_MANAGER_CONNECT) };
        if (!scm)
        {
            Logger::warn(L"Failed to open SCM: {}", get_last_error_or_default(GetLastError()));
            return;
        }

        wil::unique_schandle service{ OpenServiceW(scm.get(), kStaleServiceName, SERVICE_STOP | SERVICE_QUERY_STATUS | DELETE) };
        if (!service)
        {
            Logger::info(L"Stale MWB service not removed (open failed): {}", get_last_error_or_default(GetLastError()));
            return;
        }

        SERVICE_STATUS ss{};
        if (ControlService(service.get(), SERVICE_CONTROL_STOP, &ss))
        {
            for (int i = 0; i < 10 && QueryServiceStatus(service.get(), &ss) && ss.dwCurrentState == SERVICE_STOP_PENDING; ++i)
            {
                Sleep(500);
            }
        }

        if (!DeleteService(service.get()))
        {
            Logger::warn(L"Failed to delete stale MWB service: {}", get_last_error_or_default(GetLastError()));
            return;
        }

        Logger::info(L"Removed stale MWB service");
        Trace::MouseWithoutBorders::ToggleServiceRegistration(false);
    }

public:
    MouseWithoutBorders()
    {
        app_name = L"MouseWithoutBorders";
        app_key = app_name;

        LoggerHelpers::init_logger(app_key, L"ModuleInterface", LogSettings::mouseWithoutBordersLoggerName);

        try
        {
            std::filesystem::path oldLogPath(PTSettingsHelper::get_module_save_folder_location(app_key));
            oldLogPath.append("LogsModuleInterface");
            LoggerHelpers::delete_old_log_folder(oldLogPath);
        }
        catch (...)
        {
        }
    }

    // Return the configured status for the gpo policy for the module
    virtual powertoys_gpo::gpo_rule_configured_t gpo_policy_enabled_configuration() override
    {
        return powertoys_gpo::getConfiguredMouseWithoutBordersEnabledValue();
    }

    virtual void destroy() override
    {
        shutdown_processes();
        delete this;
    }

    virtual const wchar_t* get_name() override
    {
        return MODULE_NAME;
    }

    virtual bool get_config(wchar_t* buffer, int* buffer_size) override
    {
        try
        {
            HINSTANCE hinstance = reinterpret_cast<HINSTANCE>(&__ImageBase);
            PowerToysSettings::Settings settings(hinstance, get_name());
            settings.set_description(MODULE_DESC);
            return settings.serialize_to_buffer(buffer, buffer_size);
        }
        catch (...)
        {
            return false;
        }
    }

    virtual const wchar_t* get_key() override
    {
        return app_key.c_str();
    }

    virtual void set_config(const wchar_t* config) override
    {
        try
        {
            PowerToysSettings::PowerToyValues values =
                PowerToysSettings::PowerToyValues::from_json_string(config, get_key());
            // The runtime watches settings.json and reloads on change.
            values.save_to_settings_file();
        }
        catch (...)
        {
            Logger::error(L"MouseWithoutBorders: failed to parse/save settings");
        }
    }

    virtual void enable() override
    {
        Trace::MouseWithoutBorders::Enable(true);
        m_enabled = true;
        try
        {
            launch_process();
        }
        catch (...)
        {
            Logger::error(L"MouseWithoutBorders: failed to launch process");
        }
    }

    virtual void disable() override
    {
        if (m_enabled)
        {
            Trace::MouseWithoutBorders::Enable(false);
            Logger::trace(L"Disabling MouseWithoutBorders...");
            shutdown_processes();
        }
        m_enabled = false;
    }

    virtual bool is_enabled() override
    {
        return m_enabled;
    }

    virtual bool on_hotkey(size_t /*hotkeyId*/) override
    {
        // Hotkeys are handled by the runtime's own keyboard hook.
        return false;
    }

    virtual size_t get_hotkeys(Hotkey* hotkeys, size_t buffer_size) override
    {
        constexpr size_t num_hotkeys = kHotkeyDefaults.size();
        if (!hotkeys || buffer_size < num_hotkeys)
        {
            return num_hotkeys;
        }

        json::JsonObject properties;
        try
        {
            auto values = PowerToysSettings::PowerToyValues::load_from_settings_file(MODULE_NAME);
            const auto root = values.get_raw_json();
            if (json::has(root, L"properties", json::JsonValueType::Object))
            {
                properties = root.GetNamedObject(L"properties");
            }
        }
        catch (...)
        {
            // Missing or malformed settings: defaults below.
        }

        for (size_t i = 0; i < num_hotkeys; ++i)
        {
            hotkeys[i] = parse_hotkey(properties, kHotkeyDefaults[i]);
            hotkeys[i].id = static_cast<int>(i);
        }

        return num_hotkeys;
    }

    void launch_add_firewall_process()
    {
        Logger::trace(L"Starting Process to add firewall rule");

        const std::wstring executable_path =
            (std::filesystem::path(get_module_folderpath(g_hInst_MouseWithoutBorders)) / kExecutableName).wstring();

        std::wstring executable_args = L"/S /c \"";
        executable_args.append(L"echo \"Deleting existing inbound firewall rules for PowerToys.MouseWithoutBorders.exe\"");
        executable_args.append(L" & netsh advfirewall firewall delete rule dir=in name=all program=\"");
        executable_args.append(executable_path);
        executable_args.append(L"\" & echo \"Adding an inbound firewall rule for PowerToys.MouseWithoutBorders.exe\"");
        executable_args.append(L" & netsh advfirewall firewall add rule name=\"PowerToys.MouseWithoutBorders\" dir=in action=allow program=\"");
        executable_args.append(executable_path);
        executable_args.append(L"\" enable=yes remoteip=any profile=any protocol=tcp & pause\"");

        SHELLEXECUTEINFOW sei{ sizeof(sei) };
        sei.fMask = SEE_MASK_FLAG_NO_UI;
        sei.lpFile = L"cmd.exe";
        sei.nShow = SW_SHOWNORMAL;
        sei.lpParameters = executable_args.c_str();
        sei.lpVerb = L"runas";

        if (ShellExecuteExW(&sei))
        {
            Logger::trace("Successfully started the firewall rule adding process");
        }
        else
        {
            Logger::error(L"The firewall rule adding process failed to start. {}", get_last_error_or_default(GetLastError()));
        }
    }

    virtual void call_custom_action(const wchar_t* action) override
    {
        try
        {
            PowerToysSettings::CustomActionObject action_object =
                PowerToysSettings::CustomActionObject::from_json_string(action);

            if (action_object.get_name() == L"add_firewall")
            {
                launch_add_firewall_process();
                Trace::MouseWithoutBorders::AddFirewallRule();
            }
            else if (action_object.get_name() == L"uninstall_service")
            {
                uninstall_stale_service();
            }
        }
        catch (...)
        {
            Logger::error(L"Failed to parse action.");
        }
    }
};

extern "C" __declspec(dllexport) PowertoyModuleIface* __cdecl powertoy_create()
{
    return new MouseWithoutBorders();
}
