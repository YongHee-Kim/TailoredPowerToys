#include "pch.h"
#include <interface/powertoy_module_interface.h>
#include <common/SettingsAPI/settings_helpers.h>
#include <common/SettingsAPI/settings_objects.h>
#include <common/interop/shared_constants.h>
#include <common/logger/logger.h>
#include <common/utils/process_path.h>
#include <common/utils/resources.h>
#include <common/utils/winapi_error.h>
#include <wil/resource.h>

#include <filesystem>

#include "AwakeConstants.h"
#include "resource.h"
#include "trace.h"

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

namespace
{
    constexpr const wchar_t* MODULE_NAME = L"Awake";
    constexpr const wchar_t* MODULE_DESC = L"A module that keeps your computer awake on-demand.";
    constexpr DWORD AWAKE_EXIT_TIMEOUT_MS = 2000;
}

class Awake : public PowertoyModuleIface
{
    std::wstring app_name;
    std::wstring app_key;

private:
    bool m_enabled = false;
    PROCESS_INFORMATION p_info = {};

    void close_process_handles() noexcept
    {
        if (p_info.hThread != nullptr)
        {
            CloseHandle(p_info.hThread);
        }
        if (p_info.hProcess != nullptr)
        {
            CloseHandle(p_info.hProcess);
        }
        p_info = {};
    }

    bool is_process_running() const noexcept
    {
        return p_info.hProcess != nullptr && WaitForSingleObject(p_info.hProcess, 0) == WAIT_TIMEOUT;
    }

    bool launch_process()
    {
        if (p_info.hProcess != nullptr)
        {
            close_process_handles();
        }

        // Clear any stale exit event before starting a fresh Awake instance.
        if (wil::unique_handle existingExitEvent{ OpenEventW(EVENT_MODIFY_STATE, FALSE, CommonSharedConstants::AWAKE_EXIT_EVENT) })
        {
            ResetEvent(existingExitEvent.get());
        }

        Logger::trace(L"Launching PowerToys Awake process");
        const DWORD powertoys_pid = GetCurrentProcessId();
        const std::wstring module_dir = get_module_folderpath(reinterpret_cast<HMODULE>(&__ImageBase));
        const std::wstring application_path = (std::filesystem::path(module_dir) / L"PowerToys.Awake.exe").wstring();
        const std::wstring executable_args = L"--use-pt-config --pid " + std::to_wstring(powertoys_pid);
        std::wstring full_command_path = L"\"" + application_path + L"\" " + executable_args;

        Logger::trace(L"PowerToys Awake launching with parameters: {}", executable_args);

        STARTUPINFOW info = {};
        info.cb = sizeof(info);
        PROCESS_INFORMATION launched = {};

        if (!CreateProcessW(
                application_path.c_str(),
                full_command_path.data(),
                nullptr,
                nullptr,
                FALSE,
                0,
                nullptr,
                module_dir.c_str(),
                &info,
                &launched))
        {
            const DWORD error = GetLastError();
            Logger::error(L"PowerToys Awake failed to start with error: {} ({})", error, get_last_error_or_default(error));
            p_info = {};
            return false;
        }

        if (launched.hThread != nullptr)
        {
            CloseHandle(launched.hThread);
            launched.hThread = nullptr;
        }
        p_info = launched;
        return true;
    }

public:
    Awake()
    {
        app_name = GET_RESOURCE_STRING(IDS_AWAKE_NAME);
        app_key = AwakeConstants::ModuleKey;
        std::filesystem::path logFilePath(PTSettingsHelper::get_module_save_folder_location(app_key));
        logFilePath.append(LogSettings::awakeLogPath);
        Logger::init("awake", logFilePath.wstring(), PTSettingsHelper::get_log_settings_file_location());
        Logger::info("Awake module interface object is constructing");
    }

    ~Awake() = default;

    powertoys_gpo::gpo_rule_configured_t gpo_policy_enabled_configuration() override
    {
        return powertoys_gpo::getConfiguredAwakeEnabledValue();
    }

    void destroy() override
    {
        disable();
        delete this;
    }

    const wchar_t* get_name() override
    {
        return MODULE_NAME;
    }

    bool get_config(wchar_t* buffer, int* buffer_size) override
    {
        HINSTANCE hinstance = reinterpret_cast<HINSTANCE>(&__ImageBase);

        PowerToysSettings::Settings settings(hinstance, get_name());
        settings.set_description(MODULE_DESC);

        return settings.serialize_to_buffer(buffer, buffer_size);
    }

    const wchar_t* get_key() override
    {
        return app_key.c_str();
    }

    void set_config(const wchar_t* config) override
    {
        if (config == nullptr)
        {
            return;
        }

        try
        {
            PowerToysSettings::PowerToyValues values =
                PowerToysSettings::PowerToyValues::from_json_string(config, get_key());
            values.save_to_settings_file();
        }
        catch (const std::exception& ex)
        {
            Logger::warn("Failed to parse or save Awake configuration: {}", ex.what());
        }
        catch (const winrt::hresult_error& ex)
        {
            Logger::warn(L"Failed to parse or save Awake configuration (HRESULT 0x{:08X}): {}", static_cast<uint32_t>(ex.code().value), ex.message().c_str());
        }
    }

    void enable() override
    {
        if (is_process_running())
        {
            m_enabled = true;
            return;
        }

        Trace::EnableAwake(true);
        m_enabled = launch_process();
    }

    void disable() override
    {
        if (m_enabled || p_info.hProcess != nullptr)
        {
            Trace::EnableAwake(false);
            Logger::trace(L"Disabling Awake...");

            wil::unique_handle exitEvent{ CreateEventW(nullptr, TRUE, FALSE, CommonSharedConstants::AWAKE_EXIT_EVENT) };
            bool signaled = false;
            if (!exitEvent)
            {
                Logger::warn(L"Failed to create exit event for PowerToys Awake. {}", get_last_error_or_default(GetLastError()));
            }
            else if (!SetEvent(exitEvent.get()))
            {
                Logger::warn(L"Failed to signal exit event for PowerToys Awake. {}", get_last_error_or_default(GetLastError()));
            }
            else
            {
                Logger::trace(L"Signaled exit event for PowerToys Awake.");
                signaled = true;
            }

            if (p_info.hProcess != nullptr)
            {
                bool exited = false;
                if (signaled)
                {
                    const DWORD waitResult = WaitForSingleObject(p_info.hProcess, AWAKE_EXIT_TIMEOUT_MS);
                    exited = (waitResult == WAIT_OBJECT_0);
                }

                if (!exited && WaitForSingleObject(p_info.hProcess, 0) == WAIT_TIMEOUT)
                {
                    Logger::warn(L"PowerToys Awake did not exit cleanly within {} ms; terminating process.", AWAKE_EXIT_TIMEOUT_MS);
                    if (!TerminateProcess(p_info.hProcess, 1))
                    {
                        const DWORD error = GetLastError();
                        Logger::warn(L"Failed to terminate PowerToys Awake. {}", get_last_error_or_default(error));
                    }
                    else
                    {
                        WaitForSingleObject(p_info.hProcess, AWAKE_EXIT_TIMEOUT_MS);
                    }
                }

                close_process_handles();
            }

            if (exitEvent)
            {
                ResetEvent(exitEvent.get());
            }
        }

        m_enabled = false;
    }

    bool is_enabled() override
    {
        return m_enabled;
    }
};

extern "C" __declspec(dllexport) PowertoyModuleIface* __cdecl powertoy_create()
{
    return new Awake();
}
