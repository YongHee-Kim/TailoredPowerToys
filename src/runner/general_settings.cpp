#include "pch.h"
#include "general_settings.h"
#include "general_settings_reader.h"
#include "general_settings_writer.h"
#include "auto_start_helper.h"
#include "tray_icon.h"
#include "Generated files/resource.h"
#include "hotkey_conflict_detector.h"
#include "sparse_package_reconcile.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <memory>

#include <common/SettingsAPI/FileWatcher.h>
#include <common/SettingsAPI/settings_helpers.h>
#include "powertoy_module.h"
#include <common/themes/windows_colors.h>

#include "trace.h"
#include <ShlObj.h>
#include <common/utils/elevation.h>
#include <common/utils/modulesRegistry.h>
#include <common/utils/package.h>
#include <common/utils/process_path.h>
#include <common/version/version.h>
#include <common/utils/resources.h>

namespace
{
    json::JsonValue create_empty_shortcut_array_value()
    {
        return json::JsonValue::Parse(L"[]");
    }

    void ensure_ignored_conflict_properties_shape(json::JsonObject& obj)
    {
        if (!json::has(obj, L"ignored_shortcuts", json::JsonValueType::Array))
        {
            obj.SetNamedValue(L"ignored_shortcuts", create_empty_shortcut_array_value());
        }
    }

    // target_enabled must already have GPO applied (get_module_for_enabled_state does that).
    void reconcile_sparse_package(const std::wstring& name, bool target_enabled)
    {
        if (const auto* registration = find_known_module(name))
        {
            request_sparse_package_reconcile(*registration, target_enabled);
        }
    }

    void unapply_registry_preview_shell_verb_if_present()
    {
        wil::unique_hkey key;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Classes\\regfile\\shell\\preview", 0, KEY_READ, key.put()) != ERROR_SUCCESS)
        {
            return;
        }
        key.reset();

        if (!getRegistryPreviewChangeSet(get_module_folderpath(), true).unApply())
        {
            Logger::error(L"Failed to unapply Registry Preview shell verb registry changes");
        }
        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    }

    json::JsonObject create_default_ignored_conflict_properties()
    {
        json::JsonObject obj;
        ensure_ignored_conflict_properties_shape(obj);
        return obj;
    }

    DashboardSortOrder parse_dashboard_sort_order(const json::JsonObject& obj, DashboardSortOrder fallback)
    {
        if (json::has(obj, L"dashboard_sort_order", json::JsonValueType::Number))
        {
            const auto raw_value = static_cast<int>(obj.GetNamedNumber(L"dashboard_sort_order", static_cast<double>(static_cast<int>(fallback))));
            return raw_value == static_cast<int>(DashboardSortOrder::ByStatus) ? DashboardSortOrder::ByStatus : DashboardSortOrder::Alphabetical;
        }

        if (json::has(obj, L"dashboard_sort_order", json::JsonValueType::String))
        {
            const auto raw = obj.GetNamedString(L"dashboard_sort_order");
            if (raw == L"ByStatus")
            {
                return DashboardSortOrder::ByStatus;
            }

            if (raw == L"Alphabetical")
            {
                return DashboardSortOrder::Alphabetical;
            }
        }

        return fallback;
    }

    std::optional<json::JsonObject> load_general_settings_checked()
    {
        return general_settings::load_from_file_checked(PTSettingsHelper::get_powertoys_general_save_file_location());
    }

    constexpr ULONGLONG SELF_WRITE_SUPPRESS_MS = 500;
    constexpr DWORD RELOAD_DEBOUNCE_MS = 150;

    std::atomic<ULONGLONG> g_last_self_write_tick{ 0 };
    std::atomic_bool g_has_self_write{ false };
    std::atomic_bool g_reload_pending{ false };

    struct SettingsWatcherState
    {
        std::mutex mutex;
        std::condition_variable cv;
        bool stopRequested = false;
        bool reloadScheduled = false;
        std::chrono::steady_clock::time_point reloadDueTime{};
        std::thread worker;
        std::unique_ptr<FileWatcher> watcher;
    };

    std::mutex g_settings_watcher_mutex;
    std::shared_ptr<SettingsWatcherState> g_settings_watcher_state;
}

// TODO: would be nice to get rid of these globals, since they're basically cached json settings
static std::wstring settings_theme = L"system";
static bool show_tray_icon = true;
static bool show_theme_adaptive_tray_icon = false;
static bool run_as_elevated = false;
static bool show_new_updates_toast_notification = true;
static bool download_updates_automatically = true;
static bool include_prerelease_updates = false;
static bool show_whats_new_after_updates = true;
static bool enable_experimentation = true;
static bool enable_warnings_elevated_apps = true;
static bool enable_quick_access = true;
static PowerToysSettings::HotkeyObject quick_access_shortcut;
static DashboardSortOrder dashboard_sort_order = DashboardSortOrder::Alphabetical;
static json::JsonObject ignored_conflict_properties = create_default_ignored_conflict_properties();

json::JsonObject GeneralSettings::to_json()
{
    json::JsonObject result;

    auto ignoredProps = ignoredConflictProperties;
    ensure_ignored_conflict_properties_shape(ignoredProps);

    result.SetNamedValue(L"startup", json::value(isStartupEnabled));
    if (!startupDisabledReason.empty())
    {
        result.SetNamedValue(L"startup_disabled_reason", json::value(startupDisabledReason));
    }

    json::JsonObject enabled;
    for (const auto& [name, isEnabled] : isModulesEnabledMap)
    {
        enabled.SetNamedValue(name, json::value(isEnabled));
    }
    result.SetNamedValue(L"enabled", std::move(enabled));

    result.SetNamedValue(L"show_tray_icon", json::value(showSystemTrayIcon));
    result.SetNamedValue(L"show_theme_adaptive_tray_icon", json::value(showThemeAdaptiveTrayIcon));
    result.SetNamedValue(L"is_elevated", json::value(isElevated));
    result.SetNamedValue(L"run_elevated", json::value(isRunElevated));
    result.SetNamedValue(L"show_new_updates_toast_notification", json::value(showNewUpdatesToastNotification));
    result.SetNamedValue(L"download_updates_automatically", json::value(downloadUpdatesAutomatically));
    result.SetNamedValue(L"include_prerelease_updates", json::value(includePrereleaseUpdates));
    result.SetNamedValue(L"show_whats_new_after_updates", json::value(showWhatsNewAfterUpdates));
    result.SetNamedValue(L"enable_experimentation", json::value(enableExperimentation));
    result.SetNamedValue(L"dashboard_sort_order", json::value(static_cast<int>(dashboardSortOrder)));
    result.SetNamedValue(L"is_admin", json::value(isAdmin));
    result.SetNamedValue(L"enable_warnings_elevated_apps", json::value(enableWarningsElevatedApps));
    result.SetNamedValue(L"enable_quick_access", json::value(enableQuickAccess));
    result.SetNamedValue(L"quick_access_shortcut", quickAccessShortcut.get_json());
    result.SetNamedValue(L"theme", json::value(theme));
    result.SetNamedValue(L"system_theme", json::value(systemTheme));
    result.SetNamedValue(L"powertoys_version", json::value(powerToysVersion));
    result.SetNamedValue(L"ignored_conflict_properties", json::value(ignoredProps));

    return result;
}

namespace
{
    void update_cached_general_settings(const json::JsonObject& loaded)
    {
        settings_theme = loaded.GetNamedString(L"theme", L"system");
        if (settings_theme != L"dark" && settings_theme != L"light")
        {
            settings_theme = L"system";
        }
        show_tray_icon = loaded.GetNamedBoolean(L"show_tray_icon", true);
        show_theme_adaptive_tray_icon = loaded.GetNamedBoolean(L"show_theme_adaptive_tray_icon", false);
        run_as_elevated = loaded.GetNamedBoolean(L"run_elevated", false);
        show_new_updates_toast_notification = loaded.GetNamedBoolean(L"show_new_updates_toast_notification", true);
        download_updates_automatically = loaded.GetNamedBoolean(L"download_updates_automatically", true) && check_user_is_admin();
        include_prerelease_updates = loaded.GetNamedBoolean(L"include_prerelease_updates", false);
        show_whats_new_after_updates = loaded.GetNamedBoolean(L"show_whats_new_after_updates", true);
        enable_experimentation = loaded.GetNamedBoolean(L"enable_experimentation", true);
        enable_warnings_elevated_apps = loaded.GetNamedBoolean(L"enable_warnings_elevated_apps", true);
        enable_quick_access = loaded.GetNamedBoolean(L"enable_quick_access", true);
        if (json::has(loaded, L"quick_access_shortcut", json::JsonValueType::Object))
        {
            quick_access_shortcut = PowerToysSettings::HotkeyObject::from_json(loaded.GetNamedObject(L"quick_access_shortcut"));
        }
        dashboard_sort_order = parse_dashboard_sort_order(loaded, dashboard_sort_order);

        if (json::has(loaded, L"ignored_conflict_properties", json::JsonValueType::Object))
        {
            ignored_conflict_properties = loaded.GetNamedObject(L"ignored_conflict_properties");
        }
        else
        {
            ignored_conflict_properties = create_default_ignored_conflict_properties();
        }

        ensure_ignored_conflict_properties_shape(ignored_conflict_properties);
    }
}

void mark_general_settings_self_write()
{
    g_last_self_write_tick.store(GetTickCount64(), std::memory_order_release);
    g_has_self_write.store(true, std::memory_order_release);
}

json::JsonObject load_general_settings()
{
    auto loaded_opt = load_general_settings_checked();
    if (!loaded_opt.has_value())
    {
        Logger::warn(L"load_general_settings: Skipping global state update due to transient read error on settings.json.");
        return json::JsonObject{};
    }
    auto loaded = std::move(loaded_opt).value();
    update_cached_general_settings(loaded);

    return loaded;
}

GeneralSettings get_general_settings()
{
    const bool is_user_admin = check_user_is_admin();
    GeneralSettings settings
    {
        .showSystemTrayIcon = show_tray_icon,
        .showThemeAdaptiveTrayIcon = show_theme_adaptive_tray_icon,
        .isElevated = is_process_elevated(),
        .isRunElevated = run_as_elevated,
        .isAdmin = is_user_admin,
        .enableWarningsElevatedApps = enable_warnings_elevated_apps,
        .enableQuickAccess = enable_quick_access,
        .quickAccessShortcut = quick_access_shortcut,
        .showNewUpdatesToastNotification = show_new_updates_toast_notification,
        .downloadUpdatesAutomatically = download_updates_automatically && is_user_admin,
        .includePrereleaseUpdates = include_prerelease_updates,
        .showWhatsNewAfterUpdates = show_whats_new_after_updates,
        .enableExperimentation = enable_experimentation,
    .dashboardSortOrder = dashboard_sort_order,
        .theme = settings_theme,
        .systemTheme = WindowsColors::is_dark_mode() ? L"dark" : L"light",
        .powerToysVersion = get_product_version(),
        .ignoredConflictProperties = ignored_conflict_properties
    };

    ensure_ignored_conflict_properties_shape(settings.ignoredConflictProperties);

    settings.isStartupEnabled = is_auto_start_task_active_for_this_user();

    // Initialize module enabled map from durable settings.json so all modules, including
    // those which are missing or which failed to load, are represented.
    try
    {
        auto loaded_opt = load_general_settings_checked();
        if (!loaded_opt.has_value())
        {
            settings.isDataLoadedSuccessfully = false;
        }
        else
        {
            const json::JsonObject& loaded = *loaded_opt;

            if (json::has(loaded, L"enabled", json::JsonValueType::Object))
            {
                auto enabled_obj = loaded.GetNamedObject(L"enabled");
                for (const auto& elem : enabled_obj)
                {
                    if (elem.Value().ValueType() == json::JsonValueType::Boolean)
                    {
                        settings.isModulesEnabledMap[std::wstring{ elem.Key() }] = elem.Value().GetBoolean();
                    }
                }
            }
        }
    }
    catch (...)
    {
        settings.isDataLoadedSuccessfully = false;
    }

    // Unloaded known modules are not running, so represent them explicitly instead of letting
    // Settings fall back to its own defaults. This may run on update threads, so read under the lock.
    std::scoped_lock lock(modules_mutex());
    for (const auto& registration : known_modules())
    {
        const std::wstring name{ registration.key };
        const std::wstring preferenceName{ registration.settings_key() };
        if (name != preferenceName)
        {
            if (const auto legacy = settings.isModulesEnabledMap.find(name); legacy != settings.isModulesEnabledMap.end())
            {
                settings.isModulesEnabledMap.try_emplace(preferenceName, legacy->second);
                settings.isModulesEnabledMap.erase(legacy);
            }
        }
        if (!modules().contains(name))
        {
            const auto saved = settings.isModulesEnabledMap.find(preferenceName);
            settings.isModulesEnabledMap[preferenceName] = registration.unloaded_state(saved != settings.isModulesEnabledMap.end() ? std::optional<bool>{ saved->second } : std::nullopt);
        }
    }

    // Overlay the active runtime states from loaded modules.
    for (auto& [name, powertoy] : modules())
    {
        const auto* registration = find_known_module(name);
        settings.isModulesEnabledMap[registration ? std::wstring{ registration->settings_key() } : name] = powertoy->is_enabled();
    }

    return settings;
}

void apply_module_status_update(const json::JsonObject& module_config, bool save, bool strict)
{
    Logger::info(L"apply_module_status_update: {}", std::wstring{ module_config.ToString() });

    // Expected format: {"ModuleName": true/false} - only one module per update
    auto iter = module_config.First();
    if (!iter.HasCurrent())
    {
        Logger::warn(L"apply_module_status_update: Empty module config");
        return;
    }

    const auto& element = iter.Current();
    const auto value = element.Value();
    if (value.ValueType() != json::JsonValueType::Boolean)
    {
        Logger::warn(L"apply_module_status_update: Invalid value type for module status");
        return;
    }

    const std::wstring requestedName{ element.Key().c_str() };
    bool target_enabled = value.GetBoolean();

    const auto* registration = find_known_module(requestedName);
    const std::wstring name{ registration ? registration->key : requestedName };
    if (strict && !registration)
    {
        throw std::runtime_error("Module is not available in the running PowerToys instance; no settings were changed.");
    }
    if (strict && registration->gpoPolicy)
    {
        const auto rule = registration->gpoPolicy();
        if (rule == powertoys_gpo::gpo_rule_configured_enabled || rule == powertoys_gpo::gpo_rule_configured_disabled)
        {
            throw std::runtime_error("Module is controlled by Group Policy and cannot be modified.");
        }
    }
    if (strict && !target_enabled && registration->has_required_preview_handler())
    {
        throw std::runtime_error("A File Explorer handler is enabled by Group Policy; the module cannot be disabled.");
    }
    if (strict && save && !load_general_settings_checked().has_value())
    {
        throw std::runtime_error("Cannot read settings.json; no module state was changed.");
    }
    auto* loaded = get_module_for_enabled_state(name, target_enabled, !strict);
    reconcile_sparse_package(name, target_enabled);
    if (loaded)
    {
        PowertoyModule& powertoy = *loaded;
        const bool module_inst_enabled = powertoy->is_enabled();

        if (module_inst_enabled != target_enabled)
        {
            if (target_enabled)
            {
                Logger::info(L"apply_module_status_update: Enabling powertoy {}", name);
                powertoy->enable();
                auto& hkmng = HotkeyConflictDetector::HotkeyConflictManager::GetInstance();
                hkmng.EnableHotkeyByModule(name);
            }
            else
            {
                Logger::info(L"apply_module_status_update: Disabling powertoy {}", name);
                powertoy->disable();
                auto& hkmng = HotkeyConflictDetector::HotkeyConflictManager::GetInstance();
                hkmng.DisableHotkeyByModule(name);
            }
            // Sync the hotkey state with the module state, so it can be removed for disabled modules.
            powertoy.UpdateHotkeyEx();
        }
        if (strict && powertoy->is_enabled() != target_enabled)
        {
            throw std::runtime_error("Module did not reach the requested state.");
        }
    }
    else
    {
        if (strict && target_enabled)
        {
            throw std::runtime_error("Module could not be loaded by the running PowerToys instance; no settings were changed.");
        }
        if (!target_enabled && name == L"RegistryPreview")
        {
            unapply_registry_preview_shell_verb_if_present();
        }
        Logger::info(L"apply_module_status_update: Module {} not loaded in memory; updating configuration only", name);
    }

    if (save)
    {
        // Load existing settings and only update the specific module's enabled state.
        auto loaded_opt = load_general_settings_checked();
        if (!loaded_opt.has_value())
        {
            if (strict)
            {
                throw std::runtime_error("Cannot read settings.json to persist the module state.");
            }
            Logger::warn(L"apply_module_status_update: Skipping save due to transient read error on settings.json.");
            return;
        }

        // Use the successful read as the base for the update, or create a new settings
        // object if the file doesn't exist.
        json::JsonObject current_settings = std::move(loaded_opt).value();

        json::JsonObject enabled;
        if (current_settings.HasKey(L"enabled"))
        {
            enabled = current_settings.GetNamedObject(L"enabled");
        }

        const bool changed = registration ? registration->update_saved_state(enabled, target_enabled) :
                                            !json::has(enabled, name, json::JsonValueType::Boolean) || enabled.GetNamedBoolean(name, !target_enabled) != target_enabled;

        if (changed)
        {
            // Update only this module's enabled state.
            if (!registration)
            {
                enabled.SetNamedValue(name, json::value(target_enabled));
            }
            current_settings.SetNamedValue(L"enabled", enabled);

            if (strict)
            {
                try
                {
                    mark_general_settings_self_write();
                    auto mark_after = wil::scope_exit([] { mark_general_settings_self_write(); });
                    general_settings::save_to_file_atomic(PTSettingsHelper::get_powertoys_general_save_file_location(), winrt::to_string(current_settings.Stringify()));
                }
                catch (...)
                {
                    throw std::runtime_error("Failed to persist settings.json; the previous file was retained. The runtime state may have changed. Check status before retrying.");
                }
            }
            else
            {
                mark_general_settings_self_write();
                auto mark_after = wil::scope_exit([] { mark_general_settings_self_write(); });
                PTSettingsHelper::save_general_settings(current_settings);
            }

            GeneralSettings settings_for_trace = get_general_settings();
            Trace::SettingsChanged(settings_for_trace);
        }
    }
}

void apply_general_settings(const json::JsonObject& general_configs, bool save)
{
    if (general_configs.Size() == 0)
    {
        Logger::warn(L"apply_general_settings: Empty configuration provided; skipping application.");
        return;
    }

    std::wstring old_settings_json_string;
    if (save)
    {
        old_settings_json_string = get_general_settings().to_json().Stringify().c_str();
    }

    Logger::info(L"apply_general_settings: {}", std::wstring{ general_configs.ToString() });
    run_as_elevated = general_configs.GetNamedBoolean(L"run_elevated", false);

    enable_warnings_elevated_apps = general_configs.GetNamedBoolean(L"enable_warnings_elevated_apps", true);

    enable_quick_access = general_configs.GetNamedBoolean(L"enable_quick_access", true);
    if (json::has(general_configs, L"quick_access_shortcut", json::JsonValueType::Object))
    {
        quick_access_shortcut = PowerToysSettings::HotkeyObject::from_json(general_configs.GetNamedObject(L"quick_access_shortcut"));
    }

    show_new_updates_toast_notification = general_configs.GetNamedBoolean(L"show_new_updates_toast_notification", true);

    download_updates_automatically = general_configs.GetNamedBoolean(L"download_updates_automatically", true);
    include_prerelease_updates = general_configs.GetNamedBoolean(L"include_prerelease_updates", false);
    show_whats_new_after_updates = general_configs.GetNamedBoolean(L"show_whats_new_after_updates", true);

    enable_experimentation = general_configs.GetNamedBoolean(L"enable_experimentation", true);
    dashboard_sort_order = parse_dashboard_sort_order(general_configs, dashboard_sort_order);

    // apply_general_settings is called by the runner's WinMain, so we can just force the run at startup gpo rule here.
    auto gpo_run_as_startup = powertoys_gpo::getConfiguredRunAtStartupValue();

    if (json::has(general_configs, L"startup", json::JsonValueType::Boolean))
    {
        bool startup = general_configs.GetNamedBoolean(L"startup");

        if (gpo_run_as_startup == powertoys_gpo::gpo_rule_configured_enabled)
        {
            startup = true;
        }
        else if (gpo_run_as_startup == powertoys_gpo::gpo_rule_configured_disabled)
        {
            startup = false;
        }

        if (startup)
        {
            if (is_process_elevated())
            {
                delete_auto_start_task_for_this_user();
                create_auto_start_task_for_this_user(run_as_elevated);
            }
            else
            {
                if (!is_auto_start_task_active_for_this_user())
                {
                    delete_auto_start_task_for_this_user();
                    create_auto_start_task_for_this_user(false);

                    run_as_elevated = false;
                }
                else if (!general_configs.GetNamedBoolean(L"run_elevated", false))
                {
                    delete_auto_start_task_for_this_user();
                    create_auto_start_task_for_this_user(false);
                }
            }
        }
        else
        {
            delete_auto_start_task_for_this_user();
        }
    }
    else
    {
        delete_auto_start_task_for_this_user();
        if (gpo_run_as_startup == powertoys_gpo::gpo_rule_configured_enabled || gpo_run_as_startup == powertoys_gpo::gpo_rule_configured_not_configured)
        {
            create_auto_start_task_for_this_user(run_as_elevated);
        }
    }

    if (json::has(general_configs, L"enabled"))
    {
        for (const auto& enabled_element : general_configs.GetNamedObject(L"enabled"))
        {
            const auto value = enabled_element.Value();
            if (value.ValueType() != json::JsonValueType::Boolean)
            {
                continue;
            }
            const std::wstring requestedName{ enabled_element.Key().c_str() };
            const auto* registration = find_known_module(requestedName);
            const std::wstring name{ registration ? registration->key : requestedName };
            bool target_enabled = value.GetBoolean();
            auto* loaded = get_module_for_enabled_state(name, target_enabled);
            reconcile_sparse_package(name, target_enabled);
            if (!loaded)
            {
                if (!target_enabled && name == L"RegistryPreview")
                {
                    unapply_registry_preview_shell_verb_if_present();
                }
                continue;
            }
            PowertoyModule& powertoy = *loaded;
            const bool module_inst_enabled = powertoy->is_enabled();

            if (module_inst_enabled == target_enabled)
            {
                continue;
            }
            if (target_enabled)
            {
                Logger::info(L"apply_general_settings: Enabling powertoy {}", name);
                powertoy->enable();
                auto& hkmng = HotkeyConflictDetector::HotkeyConflictManager::GetInstance();
                hkmng.EnableHotkeyByModule(name);
            }
            else
            {
                Logger::info(L"apply_general_settings: Disabling powertoy {}", name);
                powertoy->disable();
                auto& hkmng = HotkeyConflictDetector::HotkeyConflictManager::GetInstance();
                hkmng.DisableHotkeyByModule(name);
            }
            // Sync the hotkey state with the module state, so it can be removed for disabled modules.
            powertoy.UpdateHotkeyEx();
        }
    }

    if (json::has(general_configs, L"theme", json::JsonValueType::String))
    {
        settings_theme = general_configs.GetNamedString(L"theme");
    }

    if (json::has(general_configs, L"show_tray_icon", json::JsonValueType::Boolean))
    {
        show_tray_icon = general_configs.GetNamedBoolean(L"show_tray_icon");
        set_tray_icon_visible(show_tray_icon);
    }

    if (json::has(general_configs, L"show_theme_adaptive_tray_icon", json::JsonValueType::Boolean))
    {
        bool new_theme_adaptive = general_configs.GetNamedBoolean(L"show_theme_adaptive_tray_icon");
        Logger::info(L"apply_general_settings: show_theme_adaptive_tray_icon current={}, new={}",
                     show_theme_adaptive_tray_icon, new_theme_adaptive);
        if (show_theme_adaptive_tray_icon != new_theme_adaptive)
        {
            show_theme_adaptive_tray_icon = new_theme_adaptive;
            set_tray_icon_theme_adaptive(show_theme_adaptive_tray_icon);
        }
        else
        {
            Logger::info(L"apply_general_settings: show_theme_adaptive_tray_icon unchanged, skipping update");
        }
    }
    else
    {
        Logger::warn(L"apply_general_settings: show_theme_adaptive_tray_icon not found in config");
    }

    if (json::has(general_configs, L"ignored_conflict_properties", json::JsonValueType::Object))
    {
        ignored_conflict_properties = general_configs.GetNamedObject(L"ignored_conflict_properties");
        ensure_ignored_conflict_properties_shape(ignored_conflict_properties);
    }

    if (save)
    {
        GeneralSettings save_settings = get_general_settings();

        if (!save_settings.isDataLoadedSuccessfully)
        {
            Logger::warn(L"apply_general_settings: Skipping save due to transient read error on settings.json.");
            return;
        }

        // Ensure any unloaded module enabled states are preserved in the saved settings.
        if (json::has(general_configs, L"enabled", json::JsonValueType::Object))
        {
            for (const auto& enabled_element : general_configs.GetNamedObject(L"enabled"))
            {
                const auto value = enabled_element.Value();
                if (value.ValueType() != json::JsonValueType::Boolean)
                {
                    continue; // Skip malformed entries
                }

                const std::wstring requestedName{ enabled_element.Key().c_str() };
                const auto* registration = find_known_module(requestedName);
                const std::wstring name{ registration ? registration->key : requestedName };
                const std::wstring preferenceName{ registration ? registration->settings_key() : requestedName };

                if (!find_loaded_module(name))
                {
                    const bool target_enabled = registration ? registration->apply_policy(value.GetBoolean()) : value.GetBoolean();
                    const auto saved_state = save_settings.isModulesEnabledMap.find(preferenceName);
                    if (saved_state == save_settings.isModulesEnabledMap.end() || saved_state->second != target_enabled)
                    {
                        Logger::info(L"apply_general_settings: Module {} not loaded; updating saved configuration to {}", name, target_enabled);
                        save_settings.isModulesEnabledMap[preferenceName] = target_enabled;
                    }
                }
            }
        }

        std::wstring new_settings_json_string = save_settings.to_json().Stringify().c_str();
        if (old_settings_json_string != new_settings_json_string)
        {
            mark_general_settings_self_write();
            auto mark_after = wil::scope_exit([] { mark_general_settings_self_write(); });
            PTSettingsHelper::save_general_settings(save_settings.to_json());
            Trace::SettingsChanged(save_settings);
        }
    }
}

void start_enabled_powertoys()
{
    const auto general_settings = load_general_settings();
    const auto startup_plan = plan_startup_modules(known_modules(), general_settings);
    for (const auto& registration : known_modules())
    {
        if (registration.has_sparse_package())
        {
            const bool enabled = std::ranges::find(startup_plan.enabledModules, &registration) != startup_plan.enabledModules.end();
            request_sparse_package_reconcile(registration, enabled);
        }
    }

    for (const auto* registration : startup_plan.enabledModules)
    {
        const std::wstring name{ registration->key };
        if (auto* loaded = load_known_module(name))
        {
            auto& powertoy = *loaded;
            Logger::info(L"start_enabled_powertoys: Enabling powertoy {}", name);
            powertoy->enable();
            auto& hkmng = HotkeyConflictDetector::HotkeyConflictManager::GetInstance();
            hkmng.EnableHotkeyByModule(name);
            powertoy.UpdateHotkeyEx();
        }
    }

    if (!startup_plan.disabledWin11ContextMenuPackages.empty() && package::IsWin11OrGreater())
    {
        package::UnRegisterPackages(startup_plan.disabledWin11ContextMenuPackages);
    }

    if (startup_plan.unapplyDisabledRegistryPreviewShellVerb)
    {
        unapply_registry_preview_shell_verb_if_present();
    }

    Trace::ModuleStateSnapshot(get_product_version(), startup_plan);
}

void reload_general_settings_from_disk()
{
    const auto settings_path = PTSettingsHelper::get_powertoys_general_save_file_location();
    std::error_code ec;
    if (!std::filesystem::exists(settings_path, ec) || ec)
    {
        Logger::warn(L"reload_general_settings_from_disk: settings.json is missing or inaccessible; skipping reload.");
        return;
    }

    auto loaded_opt = load_general_settings_checked();
    if (!loaded_opt.has_value())
    {
        Logger::warn(L"reload_general_settings_from_disk: Skipping reload due to transient read error on settings.json.");
        return;
    }

    const json::JsonObject& loaded = *loaded_opt;
    if (loaded.Size() == 0 && (!std::filesystem::exists(settings_path, ec) || ec))
    {
        Logger::warn(L"reload_general_settings_from_disk: settings.json disappeared during reload; skipping.");
        return;
    }

    const bool previous_show_tray_icon = show_tray_icon;
    const bool previous_theme_adaptive = show_theme_adaptive_tray_icon;
    update_cached_general_settings(loaded);

    if (previous_show_tray_icon != show_tray_icon)
    {
        set_tray_icon_visible(show_tray_icon);
    }
    if (previous_theme_adaptive != show_theme_adaptive_tray_icon)
    {
        set_tray_icon_theme_adaptive(show_theme_adaptive_tray_icon);
    }

    auto& hkmng = HotkeyConflictDetector::HotkeyConflictManager::GetInstance();
    for (const auto& registration : known_modules())
    {
        const std::wstring name{ registration.key };
        const bool target_enabled = registration.is_enabled(loaded);
        PowertoyModule* loaded_module = find_loaded_module(name);
        if (target_enabled && !loaded_module)
        {
            loaded_module = load_known_module(name, false);
        }
        if (!loaded_module)
        {
            continue;
        }

        PowertoyModule& powertoy = *loaded_module;
        if (powertoy->is_enabled() != target_enabled)
        {
            if (target_enabled)
            {
                Logger::info(L"reload_general_settings_from_disk: Enabling powertoy {}", name);
                powertoy->enable();
                hkmng.EnableHotkeyByModule(name);
            }
            else
            {
                Logger::info(L"reload_general_settings_from_disk: Disabling powertoy {}", name);
                powertoy->disable();
                hkmng.DisableHotkeyByModule(name);
            }
            powertoy.UpdateHotkeyEx();
        }
    }

    Logger::info(L"reload_general_settings_from_disk: Completed settings.json reload.");
}

void start_general_settings_watcher()
{
    std::scoped_lock guard(g_settings_watcher_mutex);
    if (g_settings_watcher_state)
    {
        return;
    }

    const auto settings_path = PTSettingsHelper::get_powertoys_general_save_file_location();
    auto state = std::make_shared<SettingsWatcherState>();
    state->worker = std::thread([state]() {
        while (true)
        {
            std::unique_lock lock(state->mutex);
            state->cv.wait(lock, [&] { return state->stopRequested || state->reloadScheduled; });
            if (state->stopRequested)
            {
                return;
            }

            const auto due = state->reloadDueTime;
            if (state->cv.wait_until(lock, due, [&] { return state->stopRequested; }))
            {
                return;
            }
            if (std::chrono::steady_clock::now() < state->reloadDueTime)
            {
                continue;
            }

            state->reloadScheduled = false;
            lock.unlock();

            if (!g_reload_pending.exchange(true, std::memory_order_acq_rel))
            {
                const bool dispatched = dispatch_run_on_main_ui_thread(
                    [](PVOID) {
                        g_reload_pending.store(false, std::memory_order_release);
                        reload_general_settings_from_disk();
                    },
                    nullptr);
                if (!dispatched)
                {
                    g_reload_pending.store(false, std::memory_order_release);
                }
            }
        }
    });

    std::weak_ptr<SettingsWatcherState> weak_state = state;
    state->watcher = std::make_unique<FileWatcher>(settings_path, [weak_state]() {
        if (g_has_self_write.load(std::memory_order_acquire))
        {
            const ULONGLONG elapsed = GetTickCount64() - g_last_self_write_tick.load(std::memory_order_acquire);
            if (elapsed < SELF_WRITE_SUPPRESS_MS)
            {
                Logger::trace(L"Ignoring settings.json change within {} ms of Runner self-write", elapsed);
                return;
            }
        }

        auto active_state = weak_state.lock();
        if (!active_state)
        {
            return;
        }

        {
            std::scoped_lock lock(active_state->mutex);
            if (active_state->stopRequested)
            {
                return;
            }
            active_state->reloadScheduled = true;
            active_state->reloadDueTime = std::chrono::steady_clock::now() + std::chrono::milliseconds(RELOAD_DEBOUNCE_MS);
        }
        active_state->cv.notify_one();
    });

    g_settings_watcher_state = std::move(state);
    Logger::info(L"start_general_settings_watcher: Watching {}", settings_path);
}

void stop_general_settings_watcher()
{
    std::shared_ptr<SettingsWatcherState> state;
    {
        std::scoped_lock guard(g_settings_watcher_mutex);
        state = std::move(g_settings_watcher_state);
    }
    if (!state)
    {
        return;
    }

    {
        std::scoped_lock lock(state->mutex);
        state->stopRequested = true;
    }
    state->cv.notify_all();
    state->watcher.reset();
    if (state->worker.joinable())
    {
        state->worker.join();
    }
    g_reload_pending.store(false, std::memory_order_release);
    Logger::info(L"stop_general_settings_watcher: Stopped watching settings.json");
}
