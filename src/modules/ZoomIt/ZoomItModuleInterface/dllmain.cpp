#include "pch.h"

#include <modules/interface/powertoy_module_interface.h>
#include <common/SettingsAPI/settings_helpers.h>
#include <common/SettingsAPI/settings_objects.h>
#include <common/interop/shared_constants.h>
#include <common/logger/logger.h>
#include <common/utils/logger_helper.h>
#include <common/utils/process_path.h>
#include <common/utils/resources.h>
#include <common/utils/winapi_error.h>

#include <wil/resource.h>

#include <filesystem>
#include <format>

#include "ZoomItSettingsSync.h"
#include "trace.h"

extern "C" IMAGE_DOS_HEADER __ImageBase;

namespace
{
    constexpr wchar_t kModuleName[] = L"ZoomIt";
    constexpr wchar_t kModuleExeName[] = L"PowerToys.ZoomIt.exe";
    constexpr DWORD kGracefulExitTimeoutMs = 1500;
}

BOOL APIENTRY DllMain(HMODULE /*hModule*/,
                      DWORD ul_reason_for_call,
                      LPVOID /*lpReserved*/)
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

class ZoomItModuleInterface final : public PowertoyModuleIface
{
public:
    ZoomItModuleInterface()
    {
        app_name = kModuleName;
        app_key = kModuleName;
        LoggerHelpers::init_logger(app_key, L"ModuleInterface", LogSettings::zoomItLoggerName);
        m_reload_settings_event_handle.reset(CreateDefaultEvent(CommonSharedConstants::ZOOMIT_REFRESH_SETTINGS_EVENT));
        m_exit_event_handle.reset(CreateDefaultEvent(CommonSharedConstants::ZOOMIT_EXIT_EVENT));
    }

    PCWSTR get_name() override
    {
        return app_name.c_str();
    }

    const wchar_t* get_key() override
    {
        return app_key.c_str();
    }

    powertoys_gpo::gpo_rule_configured_t gpo_policy_enabled_configuration() override
    {
        return powertoys_gpo::getConfiguredZoomItEnabledValue();
    }

    bool get_config(wchar_t* buffer, int* buffer_size) override
    {
        HINSTANCE hinstance = reinterpret_cast<HINSTANCE>(&__ImageBase);
        PowerToysSettings::Settings settings(hinstance, get_name());
        return settings.serialize_to_buffer(buffer, buffer_size);
    }

    void set_config(const wchar_t* config) override
    {
        if (config == nullptr || config[0] == L'\0')
        {
            return;
        }
        try
        {
            const size_t synced = zoomit_sync::SyncZoomItHotkeysJsonToRegistry(config);
            if (synced > 0)
            {
                Logger::info(L"ZoomIt synced {} hotkey(s) to registry from settings update", synced);
            }
            if (m_reload_settings_event_handle)
            {
                SetEvent(m_reload_settings_event_handle.get());
            }
        }
        catch (const std::exception& e)
        {
            Logger::error("ZoomIt set_config failed: {}", e.what());
        }
    }

    void enable() override
    {
        Logger::info("ZoomIt enabling");
        Enable();
    }

    void disable() override
    {
        Logger::info("ZoomIt disabling");
        Disable(true);
    }

    bool is_enabled() override
    {
        return m_enabled;
    }

    void destroy() override
    {
        Disable(false);
        delete this;
    }

    void call_custom_action(const wchar_t* action) override
    {
        if (action == nullptr)
        {
            return;
        }
        try
        {
            PowerToysSettings::CustomActionObject action_object =
                PowerToysSettings::CustomActionObject::from_json_string(action);

            if (action_object.get_name() == L"refresh_settings" && m_reload_settings_event_handle)
            {
                SetEvent(m_reload_settings_event_handle.get());
            }
        }
        catch (const std::exception&)
        {
            Logger::error(L"Failed to parse action. {}", action);
        }
    }

private:
    bool is_enabled_by_default() const override
    {
        return false;
    }

    bool is_process_running() const noexcept
    {
        return m_hProcess && WaitForSingleObject(m_hProcess.get(), 0) == WAIT_TIMEOUT;
    }

    void Enable()
    {
        m_enabled = true;
        Trace::EnableZoomIt(true);

        if (is_process_running())
        {
            return;
        }
        m_hProcess.reset();

        // Sync any saved PowerToys ZoomIt settings.json hotkeys into HKCU before launching.
        try
        {
            const std::wstring settingsPath = PTSettingsHelper::get_module_save_folder_location(app_key) + L"\\settings.json";
            const size_t synced = zoomit_sync::SyncZoomItHotkeysFileToRegistry(settingsPath);
            if (synced > 0)
            {
                Logger::info(L"ZoomIt synced {} hotkey(s) to registry before launch", synced);
            }
        }
        catch (...)
        {
            Logger::warn(L"ZoomIt failed to pre-sync settings.json hotkeys");
        }

        if (m_reload_settings_event_handle)
        {
            ResetEvent(m_reload_settings_event_handle.get());
        }
        if (m_exit_event_handle)
        {
            ResetEvent(m_exit_event_handle.get());
        }

        const std::wstring moduleFolder = get_module_folderpath(reinterpret_cast<HMODULE>(&__ImageBase));
        if (moduleFolder.empty())
        {
            Logger::error(L"Failed to resolve ZoomIt module folder");
            return;
        }

        const std::wstring exePath = (std::filesystem::path(moduleFolder) / kModuleExeName).wstring();
        std::wstring cmdLine = std::format(L"\"{}\" {}", exePath, GetCurrentProcessId());

        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(exePath.c_str(), cmdLine.data(), nullptr, nullptr, FALSE, 0, nullptr, moduleFolder.c_str(), &si, &pi))
        {
            Logger::error(L"Failed to start ZoomIt ({}): {}", exePath, get_last_error_or_default(GetLastError()));
            return;
        }

        if (pi.hThread)
        {
            CloseHandle(pi.hThread);
        }
        m_hProcess.reset(pi.hProcess);
    }

    void Disable(bool const traceEvent) noexcept
    {
        m_enabled = false;
        if (traceEvent)
        {
            Trace::EnableZoomIt(false);
        }

        if (m_exit_event_handle)
        {
            SetEvent(m_exit_event_handle.get());
        }
        if (m_reload_settings_event_handle)
        {
            ResetEvent(m_reload_settings_event_handle.get());
        }

        if (m_hProcess)
        {
            const DWORD waitRes = WaitForSingleObject(m_hProcess.get(), kGracefulExitTimeoutMs);
            if (waitRes != WAIT_OBJECT_0)
            {
                TerminateProcess(m_hProcess.get(), 0);
                WaitForSingleObject(m_hProcess.get(), 500);
            }
            m_hProcess.reset();
        }
    }

    std::wstring app_name;
    std::wstring app_key;
    bool m_enabled = false;
    wil::unique_process_handle m_hProcess;
    wil::unique_event_nothrow m_reload_settings_event_handle;
    wil::unique_event_nothrow m_exit_event_handle;
};

extern "C" __declspec(dllexport) PowertoyModuleIface* __cdecl powertoy_create()
{
    return new ZoomItModuleInterface();
}
