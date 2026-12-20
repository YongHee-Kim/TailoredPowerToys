// dllmain.cpp : Defines the entry point for the DLL Application.
#include "pch.h"

#include "PowerDisplayProcessManager.h"
#include "resource.h"
#include "Trace.h"

#include <common/interop/shared_constants.h>
#include <common/SettingsAPI/settings_objects.h>
#include <common/utils/json.h>
#include <common/utils/logger_helper.h>
#include <common/utils/resources.h>
#include <common/utils/winapi_error.h>
#include <interface/powertoy_module_interface.h>

#include <atomic>
#include <cmath>
#include <mutex>
#include <thread>

extern "C" IMAGE_DOS_HEADER __ImageBase;

namespace
{
    constexpr wchar_t MODULE_NAME[] = L"PowerDisplay";
    constexpr wchar_t MODULE_DESC[] = L"A utility to manage display brightness and color temperature across multiple monitors.";

    constexpr wchar_t JSON_KEY_PROPERTIES[] = L"properties";
    constexpr wchar_t JSON_KEY_ACTIVATION_SHORTCUT[] = L"activation_shortcut";
    constexpr wchar_t JSON_KEY_ACTIVATION_SHORTCUT_PASCAL[] = L"ActivationShortcut";
    constexpr wchar_t JSON_KEY_VALUE[] = L"value";
    constexpr wchar_t JSON_KEY_WIN[] = L"win";
    constexpr wchar_t JSON_KEY_CTRL[] = L"ctrl";
    constexpr wchar_t JSON_KEY_SHIFT[] = L"shift";
    constexpr wchar_t JSON_KEY_ALT[] = L"alt";
    constexpr wchar_t JSON_KEY_CODE[] = L"code";

    constexpr PowertoyModuleIface::Hotkey default_hotkey() noexcept
    {
        return PowertoyModuleIface::Hotkey{
            .win = true,
            .ctrl = true,
            .shift = true,
            .alt = false,
            .key = 0x50, // 'P'
            .id = 0,
            .isShown = true
        };
    }

    void close_event_handle(HANDLE& handle) noexcept
    {
        if (handle != nullptr && handle != INVALID_HANDLE_VALUE)
        {
            CloseHandle(handle);
        }
        handle = nullptr;
    }

    bool try_extract_hotkey_object(const json::JsonObject& properties, const wchar_t* keyName, json::JsonObject& outHotkeyObject)
    {
        if (!properties.HasKey(keyName))
        {
            return false;
        }

        if (!json::has(properties, keyName, json::JsonValueType::Object))
        {
            return false;
        }

        auto candidate = properties.GetNamedObject(keyName);
        if (candidate.HasKey(JSON_KEY_VALUE))
        {
            if (!json::has(candidate, JSON_KEY_VALUE, json::JsonValueType::Object))
            {
                return false;
            }
            outHotkeyObject = candidate.GetNamedObject(JSON_KEY_VALUE);
            return true;
        }

        outHotkeyObject = std::move(candidate);
        return true;
    }
}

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

class PowerDisplayModule : public PowertoyModuleIface
{
private:
    std::atomic<bool> m_enabled = false;
    std::mutex m_stateMutex;
    std::mutex m_hotkeyMutex;
    Hotkey m_hotkey = default_hotkey();

    // Process manager handles Named Pipe communication and process lifecycle.
    PowerDisplayProcessManager m_processManager;

    // Windows Events for Settings UI / Quick Access IPC.
    HANDLE m_hRefreshEvent = nullptr;
    HANDLE m_hSendSettingsTelemetryEvent = nullptr;
    HANDLE m_hToggleEvent = nullptr;
    HANDLE m_hAutoDisableEvent = nullptr;
    HANDLE m_hStopEvent = nullptr; // Manual-reset event to signal listener termination.

    std::thread m_toggleEventThread;
    std::thread m_autoDisableEventThread;

    void close_event_handles() noexcept
    {
        close_event_handle(m_hRefreshEvent);
        close_event_handle(m_hSendSettingsTelemetryEvent);
        close_event_handle(m_hToggleEvent);
        close_event_handle(m_hAutoDisableEvent);
        close_event_handle(m_hStopEvent);
    }

    void parse_hotkey(PowerToysSettings::PowerToyValues& settings) noexcept
    {
        Hotkey parsed = default_hotkey();

        try
        {
            const auto settingsObject = settings.get_raw_json();
            if (settingsObject.GetView().Size() == 0)
            {
                Logger::info(L"PowerDisplay settings are empty; using default shortcut Win+Ctrl+Shift+P");
            }
            else if (json::has(settingsObject, JSON_KEY_PROPERTIES, json::JsonValueType::Object))
            {
                const auto props = settingsObject.GetNamedObject(JSON_KEY_PROPERTIES);
                json::JsonObject jsonHotkeyObject;
                const bool found = try_extract_hotkey_object(props, JSON_KEY_ACTIVATION_SHORTCUT, jsonHotkeyObject) ||
                                   try_extract_hotkey_object(props, JSON_KEY_ACTIVATION_SHORTCUT_PASCAL, jsonHotkeyObject);

                if (found && json::has(jsonHotkeyObject, JSON_KEY_CODE, json::JsonValueType::Number))
                {
                    const double codeNumber = jsonHotkeyObject.GetNamedNumber(JSON_KEY_CODE);
                    if (std::isfinite(codeNumber) && codeNumber >= 0.0 && codeNumber <= 255.0)
                    {
                        parsed = {};
                        if (json::has(jsonHotkeyObject, JSON_KEY_WIN, json::JsonValueType::Boolean))
                        {
                            parsed.win = jsonHotkeyObject.GetNamedBoolean(JSON_KEY_WIN);
                        }
                        if (json::has(jsonHotkeyObject, JSON_KEY_CTRL, json::JsonValueType::Boolean))
                        {
                            parsed.ctrl = jsonHotkeyObject.GetNamedBoolean(JSON_KEY_CTRL);
                        }
                        if (json::has(jsonHotkeyObject, JSON_KEY_SHIFT, json::JsonValueType::Boolean))
                        {
                            parsed.shift = jsonHotkeyObject.GetNamedBoolean(JSON_KEY_SHIFT);
                        }
                        if (json::has(jsonHotkeyObject, JSON_KEY_ALT, json::JsonValueType::Boolean))
                        {
                            parsed.alt = jsonHotkeyObject.GetNamedBoolean(JSON_KEY_ALT);
                        }
                        parsed.key = static_cast<unsigned char>(codeNumber);
                        parsed.id = 0;
                        parsed.isShown = parsed.key != 0;
                    }
                    else
                    {
                        Logger::warn(L"PowerDisplay activation shortcut code is out of range; using default Win+Ctrl+Shift+P");
                    }
                }
                else
                {
                    Logger::info(L"PowerDisplay activation shortcut missing or invalid; using default Win+Ctrl+Shift+P");
                }
            }
            else
            {
                Logger::info(L"PowerDisplay settings missing 'properties' object; using default Win+Ctrl+Shift+P");
            }
        }
        catch (const winrt::hresult_error&)
        {
            Logger::warn(L"WinRT error parsing PowerDisplay activation shortcut; using default Win+Ctrl+Shift+P");
            parsed = default_hotkey();
        }
        catch (const std::exception&)
        {
            Logger::warn(L"Error parsing PowerDisplay activation shortcut; using default Win+Ctrl+Shift+P");
            parsed = default_hotkey();
        }
        catch (...)
        {
            Logger::warn(L"Unexpected error parsing PowerDisplay activation shortcut; using default Win+Ctrl+Shift+P");
            parsed = default_hotkey();
        }

        std::lock_guard lock{ m_hotkeyMutex };
        m_hotkey = parsed;
    }

    void init_settings() noexcept
    {
        try
        {
            PowerToysSettings::PowerToyValues settings =
                PowerToysSettings::PowerToyValues::load_from_settings_file(get_key());
            parse_hotkey(settings);
        }
        catch (const winrt::hresult_error&)
        {
            Logger::warn(L"WinRT error loading PowerDisplay settings; using default shortcut Win+Ctrl+Shift+P");
        }
        catch (const std::exception&)
        {
            Logger::warn(L"Failed to load PowerDisplay settings; using default shortcut Win+Ctrl+Shift+P");
        }
        catch (...)
        {
            Logger::warn(L"Unexpected error loading PowerDisplay settings; using default shortcut Win+Ctrl+Shift+P");
        }
    }

    void start_toggle_event_listener_locked()
    {
        if (!m_hToggleEvent || !m_hStopEvent || m_toggleEventThread.joinable())
        {
            return;
        }

        m_toggleEventThread = std::thread([this]() {
            Logger::info(L"Toggle event listener thread started");

            HANDLE handles[] = { m_hToggleEvent, m_hStopEvent };
            constexpr DWORD TOGGLE_EVENT_INDEX = 0;
            constexpr DWORD STOP_EVENT_INDEX = 1;

            while (true)
            {
                const DWORD result = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
                if (result == WAIT_OBJECT_0 + TOGGLE_EVENT_INDEX)
                {
                    Logger::trace(L"Toggle event received");
                    TryTogglePowerDisplay(L"Toggle event");
                }
                else if (result == WAIT_OBJECT_0 + STOP_EVENT_INDEX)
                {
                    Logger::trace(L"Stop event received, exiting toggle listener");
                    break;
                }
                else
                {
                    Logger::warn(L"Toggle listener WaitForMultipleObjects returned unexpected result: {}", result);
                    break;
                }
            }

            Logger::info(L"Toggle event listener thread stopped");
        });
    }

    void start_auto_disable_event_listener_locked()
    {
        if (!m_hAutoDisableEvent || !m_hStopEvent || m_autoDisableEventThread.joinable())
        {
            return;
        }

        m_autoDisableEventThread = std::thread([this]() {
            Logger::info(L"AutoDisable listener thread started");

            HANDLE handles[] = { m_hAutoDisableEvent, m_hStopEvent };
            constexpr DWORD AUTO_DISABLE_INDEX = 0;
            constexpr DWORD STOP_INDEX = 1;

            const DWORD result = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
            if (result == WAIT_OBJECT_0 + AUTO_DISABLE_INDEX)
            {
                Logger::warn(L"PowerDisplay AutoDisable event received - disabling module");
                // Do not join self; leave the thread joinable so the next disable/enable/destroy joins it cleanly.
                disable_internal(true);
            }
            else if (result == WAIT_OBJECT_0 + STOP_INDEX)
            {
                Logger::trace(L"AutoDisable listener: stop event signaled");
            }
            else
            {
                Logger::warn(L"AutoDisable listener: WaitForMultipleObjects returned unexpected result: {}", result);
            }

            Logger::info(L"AutoDisable listener thread stopped");
        });
    }

    void stop_event_listeners(bool joinAutoDisable) noexcept
    {
        std::thread toggleThread;
        std::thread autoDisableThread;
        {
            std::lock_guard lock{ m_stateMutex };
            if (m_hStopEvent)
            {
                SetEvent(m_hStopEvent);
            }

            if (m_toggleEventThread.joinable())
            {
                toggleThread = std::move(m_toggleEventThread);
            }

            if (joinAutoDisable && m_autoDisableEventThread.joinable() &&
                m_autoDisableEventThread.get_id() != std::this_thread::get_id())
            {
                autoDisableThread = std::move(m_autoDisableEventThread);
            }
        }

        if (toggleThread.joinable())
        {
            toggleThread.join();
        }

        if (autoDisableThread.joinable())
        {
            autoDisableThread.join();
        }
    }

    void disable_internal(bool fromAutoDisableThread) noexcept
    {
        const bool wasEnabled = m_enabled.exchange(false);
        stop_event_listeners(!fromAutoDisableThread);

        try
        {
            m_processManager.stop();
        }
        catch (...)
        {
            Logger::error(L"Unexpected error stopping PowerDisplay process manager");
        }

        if (wasEnabled)
        {
            Trace::EnablePowerDisplay(false);
        }
    }

    bool IsActivationAllowed(const wchar_t* source)
    {
        if (gpo_policy_enabled_configuration() == powertoys_gpo::gpo_rule_configured_t::gpo_rule_configured_disabled)
        {
            Logger::warn(L"{} ignored because PowerDisplay is disabled by GPO", source);
            return false;
        }

        if (!m_enabled)
        {
            Logger::info(L"{} ignored because PowerDisplay module is disabled", source);
            return false;
        }

        return true;
    }

    bool TrySendMessage(const std::wstring& message_type, const std::wstring& message_arg, const wchar_t* source)
    {
        if (!IsActivationAllowed(source))
        {
            return false;
        }

        m_processManager.send_message(message_type, message_arg);
        return true;
    }

    bool TryTogglePowerDisplay(const wchar_t* source)
    {
        if (!IsActivationAllowed(source))
        {
            return false;
        }

        m_processManager.send_message(CommonSharedConstants::POWER_DISPLAY_TOGGLE_MESSAGE);
        Trace::ActivatePowerDisplay();
        return true;
    }

public:
    PowerDisplayModule()
    {
        LoggerHelpers::init_logger(MODULE_NAME, L"ModuleInterface", LogSettings::powerDisplayLoggerName);
        Logger::info("Power Display module is constructing");

        Logger::trace(L"Creating Windows Events for Settings UI IPC...");
        m_hRefreshEvent = CreateDefaultEvent(CommonSharedConstants::REFRESH_POWER_DISPLAY_MONITORS_EVENT);
        m_hSendSettingsTelemetryEvent = CreateDefaultEvent(CommonSharedConstants::POWER_DISPLAY_SEND_SETTINGS_TELEMETRY_EVENT);
        m_hToggleEvent = CreateDefaultEvent(CommonSharedConstants::TOGGLE_POWER_DISPLAY_EVENT);
        m_hAutoDisableEvent = CreateDefaultEvent(CommonSharedConstants::POWER_DISPLAY_AUTO_DISABLE_EVENT);
        m_hStopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);

        if (!m_hRefreshEvent || !m_hSendSettingsTelemetryEvent || !m_hToggleEvent || !m_hStopEvent || !m_hAutoDisableEvent)
        {
            Logger::error(
                L"Failed to create one or more event handles: Refresh={}, SettingsTelemetry={}, Toggle={}, Stop={}, AutoDisable={}",
                reinterpret_cast<void*>(m_hRefreshEvent),
                reinterpret_cast<void*>(m_hSendSettingsTelemetryEvent),
                reinterpret_cast<void*>(m_hToggleEvent),
                reinterpret_cast<void*>(m_hStopEvent),
                reinterpret_cast<void*>(m_hAutoDisableEvent));
        }
        else
        {
            Logger::info(L"All Windows Events created successfully");
        }

        init_settings();
    }

    ~PowerDisplayModule()
    {
        disable_internal(false);
        close_event_handles();
    }

    virtual void destroy() override
    {
        Logger::trace("PowerDisplay::destroy()");
        disable();
        close_event_handles();
        delete this;
    }

    virtual const wchar_t* get_name() override
    {
        return MODULE_NAME;
    }

    virtual const wchar_t* get_key() override
    {
        return MODULE_NAME;
    }

    virtual powertoys_gpo::gpo_rule_configured_t gpo_policy_enabled_configuration() override
    {
        return powertoys_gpo::getConfiguredPowerDisplayEnabledValue();
    }

    virtual bool is_enabled_by_default() const override
    {
        return false;
    }

    virtual bool get_config(wchar_t* buffer, int* buffer_size) override
    {
        HINSTANCE hinstance = reinterpret_cast<HINSTANCE>(&__ImageBase);

        PowerToysSettings::Settings settings(hinstance, get_name());
        settings.set_description(MODULE_DESC);

        return settings.serialize_to_buffer(buffer, buffer_size);
    }

    virtual void call_custom_action(const wchar_t* action) override
    {
        if (!action)
        {
            return;
        }

        try
        {
            const auto actionJson = json::JsonValue::Parse(action).GetObjectW();
            if (!json::has(actionJson, L"action_name", json::JsonValueType::String))
            {
                Logger::warn(L"Ignoring PowerDisplay custom action without string 'action_name'");
                return;
            }

            const std::wstring actionName{ actionJson.GetNamedString(L"action_name").c_str() };
            if (actionName == L"Launch")
            {
                Logger::trace(L"Launch action received");
                TryTogglePowerDisplay(L"Launch action");
            }
            else if (actionName == L"RefreshMonitors")
            {
                Logger::trace(L"RefreshMonitors action received, signaling refresh event");
                if (m_hRefreshEvent)
                {
                    SetEvent(m_hRefreshEvent);
                }
                else
                {
                    Logger::warn(L"Refresh event handle is null");
                }
            }
            else if (actionName == L"ApplyProfile")
            {
                Logger::trace(L"ApplyProfile action received");
                if (!json::has(actionJson, L"value", json::JsonValueType::String))
                {
                    Logger::warn(L"Ignoring ApplyProfile action without string 'value'");
                    return;
                }

                const std::wstring profileId{ actionJson.GetNamedString(L"value").c_str() };
                Logger::trace(L"ApplyProfile: profile ID = '{}'", profileId);
                TrySendMessage(CommonSharedConstants::POWER_DISPLAY_APPLY_PROFILE_MESSAGE, profileId, L"ApplyProfile action");
            }
        }
        catch (const winrt::hresult_error&)
        {
            Logger::error(L"Failed to parse PowerDisplay custom action (WinRT error): {}", action);
        }
        catch (const std::exception&)
        {
            Logger::error(L"Failed to parse action. {}", action);
        }
        catch (...)
        {
            Logger::error(L"Unexpected error handling PowerDisplay custom action");
        }
    }

    virtual void set_config(const wchar_t* config) override
    {
        if (!config)
        {
            return;
        }

        try
        {
            PowerToysSettings::PowerToyValues values =
                PowerToysSettings::PowerToyValues::from_json_string(config, get_key());

            parse_hotkey(values);
            values.save_to_settings_file();
        }
        catch (const winrt::hresult_error&)
        {
            Logger::warn(L"WinRT error parsing PowerDisplay config JSON");
        }
        catch (const std::exception&)
        {
            Logger::warn(L"Failed to parse PowerDisplay config JSON");
        }
        catch (...)
        {
            Logger::warn(L"Unexpected error parsing PowerDisplay config JSON");
        }
    }

    virtual void enable() override
    {
        Logger::info(L"enable: PowerDisplay module is being enabled");
        stop_event_listeners(true);

        {
            std::lock_guard lock{ m_stateMutex };
            m_enabled = true;

            if (m_hStopEvent)
            {
                ResetEvent(m_hStopEvent);
            }
            if (m_hAutoDisableEvent)
            {
                ResetEvent(m_hAutoDisableEvent);
            }

            m_processManager.start();
            start_toggle_event_listener_locked();
            start_auto_disable_event_listener_locked();
        }

        Trace::EnablePowerDisplay(true);
        Logger::info(L"enable: PowerDisplay module enabled successfully");
    }

    virtual void disable() override
    {
        Logger::trace(L"PowerDisplay::disable()");
        disable_internal(false);
    }

    virtual bool is_enabled() override
    {
        return m_enabled;
    }

    virtual bool on_hotkey(size_t hotkeyId) override
    {
        if (hotkeyId != 0)
        {
            return false;
        }

        return TryTogglePowerDisplay(L"Hotkey");
    }

    virtual size_t get_hotkeys(Hotkey* hotkeys, size_t buffer_size) override
    {
        Hotkey current{};
        {
            std::lock_guard lock{ m_hotkeyMutex };
            current = m_hotkey;
        }

        if (current.key == 0)
        {
            return 0;
        }

        if (hotkeys && buffer_size >= 1)
        {
            hotkeys[0] = current;
        }

        return 1;
    }

    virtual void send_settings_telemetry() override
    {
        Logger::trace(L"send_settings_telemetry: Signaling settings telemetry event");
        if (m_hSendSettingsTelemetryEvent)
        {
            SetEvent(m_hSendSettingsTelemetryEvent);
        }
        else
        {
            Logger::warn(L"send_settings_telemetry: Event handle is null");
        }
    }
};

extern "C" __declspec(dllexport) PowertoyModuleIface* __cdecl powertoy_create()
{
    return new PowerDisplayModule();
}
