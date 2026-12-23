#include "pch.h"

#include "ShortcutGuideSettings.h"
#include "ShortcutGuideConstants.h"

#include <common/SettingsAPI/settings_helpers.h>
#include <common/SettingsAPI/settings_objects.h>
#include <common/utils/excluded_apps.h>

namespace ShortcutGuide
{
    ShortcutGuideSettings LoadSettings()
    {
        ShortcutGuideSettings settings;
        json::JsonObject properties{ nullptr };
        try
        {
            auto values = PowerToysSettings::PowerToyValues::load_from_settings_file(ShortcutGuideConstants::ModuleKey);
            auto root = values.get_raw_json();
            if (!root || !json::has(root, L"properties", json::JsonValueType::Object))
            {
                return settings;
            }
            properties = root.GetNamedObject(L"properties");
        }
        catch (...)
        {
            Logger::warn("Failed to read settings. Using defaults.");
            return settings;
        }

        const auto valueObject = [&properties](const wchar_t* name, json::JsonValueType type) -> json::JsonObject {
            if (json::has(properties, name, json::JsonValueType::Object))
            {
                auto object = properties.GetNamedObject(name);
                if (json::has(object, L"value", type))
                {
                    return object;
                }
            }
            return nullptr;
        };

        try
        {
            if (const auto object = valueObject(L"disabled_apps", json::JsonValueType::String))
            {
                settings.disabledApps = object.GetNamedString(L"value").c_str();
            }
            if (const auto object = valueObject(L"use_legacy_press_win_key_behavior", json::JsonValueType::Boolean))
            {
                settings.shouldReactToPressedWinKey = object.GetNamedBoolean(L"value");
            }
            if (json::has(properties, L"open_shortcutguide", json::JsonValueType::Object))
            {
                settings.hotkey = PowerToysSettings::HotkeyObject::from_json(properties.GetNamedObject(L"open_shortcutguide")).to_string();
            }
        }
        catch (...)
        {
            Logger::warn("Some Shortcut Guide settings are malformed. Using defaults for them.");
        }
        return settings;
    }

    bool IsAppDisabled(const ShortcutGuideSettings& settings, const std::wstring& exePath)
    {
        std::vector<std::wstring> rows;
        std::wstring row;
        for (const wchar_t ch : settings.disabledApps + L"\n")
        {
            if (ch != L'\r' && ch != L'\n')
            {
                row.push_back(ch);
                continue;
            }
            while (!row.empty() && iswspace(row.back()))
            {
                row.pop_back();
            }
            row.erase(0, std::min(row.find_first_not_of(L" \t"), row.size()));
            if (!row.empty())
            {
                CharUpperBuffW(row.data(), static_cast<DWORD>(row.size()));
                rows.push_back(std::exchange(row, {}));
            }
        }

        std::wstring path = exePath;
        CharUpperBuffW(path.data(), static_cast<DWORD>(path.size()));
        return !rows.empty() && find_app_name_in_path(path, rows);
    }
}
