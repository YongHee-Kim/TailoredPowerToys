// Copyright (c) Microsoft Corporation
// The Microsoft Corporation licenses this file to you under the MIT license.
// See the LICENSE file in the project root for more information.

#include "pch.h"

#include "DisplayToggleSettings.h"
#include "resource.h"
#include "Trace.h"

#include <common/SettingsAPI/settings_objects.h>
#include <common/utils/json.h>
#include <common/utils/logger_helper.h>
#include <interface/powertoy_module_interface.h>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <format>
#include <limits>
#include <mutex>
#include <string>
#include <string_view>

extern "C" IMAGE_DOS_HEADER __ImageBase;

namespace
{
    constexpr wchar_t MODULE_KEY[] = L"DisplayToggle";
    constexpr wchar_t MODULE_NAME[] = L"Display Toggle";
    constexpr wchar_t MODULE_DESC[] = L"Quickly switch between PC Screen, Second Screen, Extend, or Duplicate display modes with an overlay and chime.";
    constexpr char LOGGER_NAME[] = "displaytoggle";
    constexpr wchar_t OVERLAY_EXE_NAME[] = L"PowerToys.DisplayToggle.exe";
    // The runner calls on_hotkey() with the index into the get_hotkeys() array, not Hotkey::id.
    constexpr int HOTKEY_ID = 0;

    std::string WideToUtf8(std::wstring_view wide)
    {
        if (wide.empty() || wide.size() > static_cast<size_t>(std::numeric_limits<int>::max()))
        {
            return {};
        }

        const int required = WideCharToMultiByte(
            CP_UTF8,
            WC_ERR_INVALID_CHARS,
            wide.data(),
            static_cast<int>(wide.size()),
            nullptr,
            0,
            nullptr,
            nullptr);
        if (required <= 0)
        {
            return {};
        }

        std::string utf8(static_cast<size_t>(required), '\0');
        const int converted = WideCharToMultiByte(
            CP_UTF8,
            WC_ERR_INVALID_CHARS,
            wide.data(),
            static_cast<int>(wide.size()),
            utf8.data(),
            required,
            nullptr,
            nullptr);
        if (converted <= 0)
        {
            return {};
        }
        return utf8;
    }

    std::filesystem::path GetModuleDirectory()
    {
        std::wstring buffer(MAX_PATH, L'\0');
        while (true)
        {
            const DWORD copied = GetModuleFileNameW(
                reinterpret_cast<HMODULE>(&__ImageBase),
                buffer.data(),
                static_cast<DWORD>(buffer.size()));
            if (copied == 0)
            {
                return {};
            }
            if (copied < buffer.size())
            {
                buffer.resize(copied);
                return std::filesystem::path(buffer).parent_path();
            }
            if (buffer.size() >= 32768)
            {
                return {};
            }
            buffer.resize(buffer.size() * 2);
        }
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

class DisplayToggleModule : public PowertoyModuleIface
{
private:
    std::atomic<bool> m_enabled = false;
    std::mutex m_settingsMutex;
    DisplayToggleCore::DisplayToggleSettings m_settings;

    void load_settings() noexcept
    {
        try
        {
            auto loaded = DisplayToggleCore::LoadSettings();
            std::lock_guard lock{ m_settingsMutex };
            m_settings = std::move(loaded);
        }
        catch (const std::exception&)
        {
            Logger::warn(L"Failed to load DisplayToggle settings; keeping current values");
        }
        catch (...)
        {
            Logger::warn(L"Unexpected error loading DisplayToggle settings; keeping current values");
        }
    }

    bool spawn_overlay()
    {
        int toggleMode = 1;
        bool playSound = true;
        {
            std::lock_guard lock{ m_settingsMutex };
            toggleMode = std::clamp(m_settings.toggleMode, 1, 3);
            playSound = m_settings.playSound;
        }

        const std::filesystem::path exeDir = GetModuleDirectory();
        if (exeDir.empty())
        {
            Logger::error(L"Failed to resolve DisplayToggle module directory");
            return false;
        }

        const std::filesystem::path exePath = exeDir / OVERLAY_EXE_NAME;
        std::wstring commandLine = std::format(L"\"{}\" --mode {}", exePath.wstring(), toggleMode);
        if (!playSound)
        {
            commandLine.append(L" --no-sound");
        }

        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};

        if (!CreateProcessW(
                exePath.c_str(),
                commandLine.data(),
                nullptr,
                nullptr,
                FALSE,
                0,
                nullptr,
                exeDir.c_str(),
                &si,
                &pi))
        {
            Logger::warn(L"Failed to launch {} (error={})", exePath.wstring(), GetLastError());
            return false;
        }

        if (pi.hThread != nullptr)
        {
            CloseHandle(pi.hThread);
        }
        if (pi.hProcess != nullptr)
        {
            CloseHandle(pi.hProcess);
        }

        Trace::ActivateDisplayToggle();
        return true;
    }

public:
    DisplayToggleModule()
    {
        LoggerHelpers::init_logger(MODULE_KEY, L"ModuleInterface", LOGGER_NAME);
        Logger::info("DisplayToggle module is constructing");
        load_settings();
    }

    ~DisplayToggleModule() = default;

    virtual void destroy() override
    {
        Logger::trace("DisplayToggle::destroy()");
        disable();
        delete this;
    }

    virtual const wchar_t* get_name() override
    {
        return MODULE_NAME;
    }

    virtual const wchar_t* get_key() override
    {
        return MODULE_KEY;
    }

    virtual powertoys_gpo::gpo_rule_configured_t gpo_policy_enabled_configuration() override
    {
        return powertoys_gpo::gpo_rule_configured_not_configured;
    }

    virtual bool is_enabled_by_default() const override
    {
        return true;
    }

    virtual bool get_config(wchar_t* buffer, int* buffer_size) override
    {
        HINSTANCE hinstance = reinterpret_cast<HINSTANCE>(&__ImageBase);

        DisplayToggleCore::DisplayToggleSettings snapshot;
        {
            std::lock_guard lock{ m_settingsMutex };
            snapshot = m_settings;
        }

        PowerToysSettings::Settings settings(hinstance, get_name());
        settings.set_description(MODULE_DESC);
        settings.add_int_spinner(
            L"toggle_mode",
            L"Toggle pair (1 = PC Screen / Second Screen, 2 = PC Screen / Extend, 3 = PC Screen / Duplicate)",
            std::clamp(snapshot.toggleMode, 1, 3),
            1,
            3,
            1);
        settings.add_bool_toggle(
            L"play_sound",
            L"Play synthesized chime on switch result",
            snapshot.playSound);
        settings.add_hotkey(
            L"activation_shortcut",
            L"Activation shortcut",
            PowerToysSettings::HotkeyObject::from_settings(
                snapshot.activationShortcut.win,
                snapshot.activationShortcut.ctrl,
                snapshot.activationShortcut.alt,
                snapshot.activationShortcut.shift,
                snapshot.activationShortcut.code));

        return settings.serialize_to_buffer(buffer, buffer_size);
    }

    virtual void set_config(const wchar_t* config) override
    {
        if (config == nullptr || *config == L'\0')
        {
            return;
        }

        try
        {
            json::JsonObject rawObj;
            if (!json::JsonObject::TryParse(config, rawObj) || !json::has(rawObj, L"properties", json::JsonValueType::Object))
            {
                Logger::warn(L"Ignoring invalid DisplayToggle config JSON");
                return;
            }

            const std::string utf8 = WideToUtf8(config);
            if (utf8.empty())
            {
                Logger::warn(L"Failed to encode DisplayToggle config JSON as UTF-8");
                return;
            }

            DisplayToggleCore::DisplayToggleSettings updated = DisplayToggleCore::ParseSettingsJson(utf8);
            {
                std::lock_guard lock{ m_settingsMutex };
                m_settings = updated;
            }

            if (!DisplayToggleCore::SaveSettings(updated))
            {
                Logger::warn(L"Failed to persist DisplayToggle settings.json");
            }
        }
        catch (const winrt::hresult_error&)
        {
            Logger::warn(L"WinRT error parsing DisplayToggle config JSON");
        }
        catch (const std::exception&)
        {
            Logger::warn(L"Failed to parse DisplayToggle config JSON");
        }
        catch (...)
        {
            Logger::warn(L"Unexpected error parsing DisplayToggle config JSON");
        }
    }

    virtual void enable() override
    {
        Logger::info(L"enable: DisplayToggle module is being enabled");
        load_settings();
        if (!m_enabled.exchange(true))
        {
            Trace::EnableDisplayToggle(true);
        }
    }

    virtual void disable() override
    {
        Logger::trace(L"DisplayToggle::disable()");
        if (m_enabled.exchange(false))
        {
            Trace::EnableDisplayToggle(false);
        }
    }

    virtual bool is_enabled() override
    {
        return m_enabled.load();
    }

    virtual size_t get_hotkeys(Hotkey* hotkeys, size_t buffer_size) override
    {
        DisplayToggleCore::HotkeyConfig shortcut;
        {
            std::lock_guard lock{ m_settingsMutex };
            shortcut = m_settings.activationShortcut;
        }

        if (shortcut.code == 0 || shortcut.code > 0xFFu)
        {
            return 0;
        }

        if (hotkeys != nullptr && buffer_size >= 1)
        {
            hotkeys[0] = Hotkey{
                .win = shortcut.win,
                .ctrl = shortcut.ctrl,
                .shift = shortcut.shift,
                .alt = shortcut.alt,
                .key = static_cast<unsigned char>(shortcut.code),
                .id = HOTKEY_ID,
                .isShown = true
            };
        }

        return 1;
    }

    virtual bool on_hotkey(size_t hotkeyId) override
    {
        if (hotkeyId != HOTKEY_ID)
        {
            return false;
        }

        if (gpo_policy_enabled_configuration() == powertoys_gpo::gpo_rule_configured_disabled)
        {
            Logger::warn(L"Hotkey ignored because DisplayToggle is disabled by GPO");
            return false;
        }

        if (!m_enabled.load())
        {
            Logger::info(L"Hotkey ignored because DisplayToggle module is disabled");
            return false;
        }

        return spawn_overlay();
    }
};

extern "C" __declspec(dllexport) PowertoyModuleIface* __cdecl powertoy_create()
{
    return new DisplayToggleModule();
}
