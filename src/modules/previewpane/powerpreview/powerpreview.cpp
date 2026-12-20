#include "pch.h"
#include <common/SettingsAPI/settings_objects.h>
#include "powerpreview.h"
#include "trace.h"
#include "Generated Files/resource.h"
#include <common/notifications/dont_show_again.h>
#include <common/notifications/notifications.h>

#include <common/utils/resources.h>
#include <common/utils/os-detect.h>
#include <common/utils/process_path.h>

#include <SettingsAPI/settings_helpers.h>

#include <wil/resource.h>

namespace
{
    constexpr bool kInstallPerUser = true;
}

// Constructor
PowerPreviewModule::PowerPreviewModule() :
    m_moduleName(GET_RESOURCE_STRING(IDS_MODULE_NAME)),
    app_key(powerpreviewConstants::ModuleKey),
    m_settingsFilePath(PTSettingsHelper::get_module_save_file_location(powerpreviewConstants::ModuleKey))
{
    const std::wstring installationDir = get_module_folderpath();

    std::filesystem::path logFilePath(PTSettingsHelper::get_module_save_folder_location(this->app_key));
    logFilePath.append(LogSettings::fileExplorerLogPath);
    Logger::init(LogSettings::fileExplorerLoggerName, logFilePath.wstring(), PTSettingsHelper::get_log_settings_file_location());

    Logger::info("Initializing PowerPreviewModule");

    m_fileExplorerModules.push_back({ .settingName = L"svg-previewer-toggle-setting",
                                      .settingDescription = GET_RESOURCE_STRING(IDS_PREVPANE_SVG_SETTINGS_DESCRIPTION),
                                      .checkModuleGPOEnabledRuleFunction = powertoys_gpo::getConfiguredSvgPreviewEnabledValue,
                                      .registryChanges = getSvgPreviewHandlerChangeSet(installationDir, kInstallPerUser) });

    m_fileExplorerModules.push_back({ .settingName = L"svg-thumbnail-toggle-setting",
                                      .settingDescription = GET_RESOURCE_STRING(IDS_SVG_THUMBNAIL_PROVIDER_SETTINGS_DESCRIPTION),
                                      .checkModuleGPOEnabledRuleFunction = powertoys_gpo::getConfiguredSvgThumbnailsEnabledValue,
                                      .registryChanges = getSvgThumbnailHandlerChangeSet(installationDir, kInstallPerUser) });

    m_fileExplorerModules.push_back({ .settingName = L"md-previewer-toggle-setting",
                                      .settingDescription = GET_RESOURCE_STRING(IDS_PREVPANE_MD_SETTINGS_DESCRIPTION),
                                      .checkModuleGPOEnabledRuleFunction = powertoys_gpo::getConfiguredMarkdownPreviewEnabledValue,
                                      .registryChanges = getMdPreviewHandlerChangeSet(installationDir, kInstallPerUser) });

    m_fileExplorerModules.push_back({ .settingName = L"pdf-previewer-toggle-setting",
                                      .settingDescription = GET_RESOURCE_STRING(IDS_PREVPANE_PDF_SETTINGS_DESCRIPTION),
                                      .checkModuleGPOEnabledRuleFunction = powertoys_gpo::getConfiguredPdfPreviewEnabledValue,
                                      .registryChanges = getPdfPreviewHandlerChangeSet(installationDir, kInstallPerUser) });

    m_fileExplorerModules.push_back({ .settingName = L"pdf-thumbnail-toggle-setting",
                                      .settingDescription = GET_RESOURCE_STRING(IDS_PDF_THUMBNAIL_PROVIDER_SETTINGS_DESCRIPTION),
                                      .checkModuleGPOEnabledRuleFunction = powertoys_gpo::getConfiguredPdfThumbnailsEnabledValue,
                                      .registryChanges = getPdfThumbnailHandlerChangeSet(installationDir, kInstallPerUser) });

    try
    {
        std::lock_guard lock(m_settingsMutex);
        ensure_default_settings_file();
        PowerToysSettings::PowerToyValues settings =
            PowerToysSettings::PowerToyValues::load_from_settings_file(PowerPreviewModule::get_key());

        apply_settings(settings, true);
    }
    catch (std::exception const& e)
    {
        Trace::InitSetErrorLoadingFile(e.what());
    }
    catch (winrt::hresult_error const& e)
    {
        Logger::error(L"Failed to initialize File Explorer settings: {}", e.message().c_str());
    }
}

PowerPreviewModule::~PowerPreviewModule()
{
    stop_settings_watcher();
}

// Destroy the powertoy and free memory.
void PowerPreviewModule::destroy()
{
    stop_settings_watcher();
    Trace::Destroyed();
    delete this;
}

// Return the localized display name of the powertoy
const wchar_t* PowerPreviewModule::get_name()
{
    return m_moduleName.c_str();
}

// Return the non localized key of the powertoy, this will be cached by the runner
const wchar_t* PowerPreviewModule::get_key()
{
    return app_key.c_str();
}

// Return JSON with the configuration options.
bool PowerPreviewModule::get_config(_Out_ wchar_t* buffer, _Out_ int* buffer_size)
{
    HINSTANCE hinstance = reinterpret_cast<HINSTANCE>(&__ImageBase);

    // Create a Settings object.
    PowerToysSettings::Settings settings(hinstance, get_name());

    // General Settings.
    settings.set_description(GET_RESOURCE_STRING(IDS_GENERAL_DESCRIPTION));
    settings.set_icon_key(GET_RESOURCE_STRING(IDS_ICON_KEY_NAME));
    settings.set_overview_link(L"https://aka.ms/PowerToysOverview_FileExplorerAddOns");

    // Preview Pane: Settings Group Header.
    settings.add_header_szLarge(
        GET_RESOURCE_STRING(IDS_PRVPANE_FILE_PREV_STTNGS_GROUP_HEADER_ID),
        GET_RESOURCE_STRING(IDS_PRVPANE_FILE_PREV_STTNGS_GROUP_DESC),
        GET_RESOURCE_STRING(IDS_PRVPANE_FILE_PREV_STTNGS_GROUP_TEXT));

    std::lock_guard lock(m_settingsMutex);
    for (auto& fileExplorerModule : m_fileExplorerModules)
    {
        settings.add_bool_toggle(
            fileExplorerModule.settingName,
            fileExplorerModule.settingDescription,
            fileExplorerModule.registryChanges.isApplied());
    }

    return settings.serialize_to_buffer(buffer, buffer_size);
}

// Called by the runner to pass the updated settings values as a serialized JSON.
void PowerPreviewModule::set_config(const wchar_t* config)
{
    try
    {
        auto settings = PowerToysSettings::PowerToyValues::from_json_string(config, get_key());
        std::lock_guard lock(m_settingsMutex);
        apply_settings(settings, false);
        save_settings_suppressed(settings);
    }
    catch (std::exception const& e)
    {
        Trace::SetConfigInvalidJSON(e.what());
    }
    catch (winrt::hresult_error const& e)
    {
        Logger::error(L"Failed to apply config JSON: {}", e.message().c_str());
    }
}

void PowerPreviewModule::enable()
{
    bool shouldStartWatcher = false;
    {
        std::lock_guard lock(m_settingsMutex);
        if (!m_enabled)
        {
            try
            {
                ensure_default_settings_file();
                apply_settings(PowerToysSettings::PowerToyValues::load_from_settings_file(get_key()), true);
            }
            catch (std::exception const& e)
            {
                Trace::InitSetErrorLoadingFile(e.what());
            }
            catch (winrt::hresult_error const& e)
            {
                Logger::error(L"Failed to load File Explorer settings during enable(): {}", e.message().c_str());
            }

            Trace::EnabledPowerPreview(true);
        }

        m_enabled = true;
        shouldStartWatcher = (m_settingsWatcher == nullptr);
    }

    if (shouldStartWatcher)
    {
        start_settings_watcher();
    }
}

// Disable active preview handlers.
void PowerPreviewModule::disable()
{
    stop_settings_watcher();

    bool notifyShell = false;
    bool wasEnabled = false;
    {
        std::lock_guard lock(m_settingsMutex);
        for (auto& fileExplorerModule : m_fileExplorerModules)
        {
            const bool wasApplied = fileExplorerModule.registryChanges.isApplied();
            if (!fileExplorerModule.registryChanges.unApply())
            {
                Logger::error(L"Couldn't disable file explorer module {} during module disable() call", fileExplorerModule.settingName);
            }
            else if (wasApplied)
            {
                notifyShell = true;
            }
        }

        wasEnabled = m_enabled;
        m_enabled = false;
    }

    if (notifyShell)
    {
        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    }

    if (wasEnabled)
    {
        Trace::EnabledPowerPreview(false);
    }
}

// Returns if the powertoys is enabled
bool PowerPreviewModule::is_enabled()
{
    std::lock_guard lock(m_settingsMutex);
    return m_enabled;
}

std::optional<FILETIME> PowerPreviewModule::get_settings_write_time() const
{
    wil::unique_handle file{ CreateFileW(
        m_settingsFilePath.c_str(),
        FILE_READ_ATTRIBUTES,
        FILE_SHARE_DELETE | FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr) };
    if (!file)
    {
        return std::nullopt;
    }

    FILETIME lastWrite{};
    if (!GetFileTime(file.get(), nullptr, nullptr, &lastWrite))
    {
        return std::nullopt;
    }

    return lastWrite;
}

void PowerPreviewModule::save_settings_suppressed(PowerToysSettings::PowerToyValues& settings)
{
    m_suppressWatcher.store(true);
    auto clearSuppress = wil::scope_exit([this] {
        m_suppressWatcher.store(false);
    });

    settings.save_to_settings_file();
    m_lastSelfWriteTime = get_settings_write_time();
}

void PowerPreviewModule::ensure_default_settings_file()
{
    std::error_code ec;
    const std::filesystem::path settingsPath{ m_settingsFilePath };
    std::filesystem::create_directories(settingsPath.parent_path(), ec);
    if (ec)
    {
        Logger::warn(L"Failed to create File Explorer settings directory {}: {}", settingsPath.parent_path().wstring(), ec.value());
        return;
    }

    if (std::filesystem::exists(settingsPath, ec) && !ec)
    {
        return;
    }

    PowerToysSettings::PowerToyValues defaults(get_name(), get_key());
    defaults.add_property(L"svg-previewer-toggle-setting", true);
    defaults.add_property(L"svg-thumbnail-toggle-setting", true);
    defaults.add_property(L"md-previewer-toggle-setting", true);
    defaults.add_property(L"pdf-previewer-toggle-setting", true);
    defaults.add_property(L"pdf-thumbnail-toggle-setting", true);
    defaults.add_property(L"svg-previewer-background-color-mode", 0);
    defaults.add_property(L"svg-previewer-background-solid-color", std::wstring_view{ L"#FFFFFF" });
    defaults.add_property(L"svg-previewer-background-checkered-shade", 0);

    save_settings_suppressed(defaults);
    Logger::info(L"Created default File Explorer settings file at {}", m_settingsFilePath);
}

void PowerPreviewModule::start_settings_watcher()
{
    std::lock_guard lock(m_settingsMutex);
    if (!m_enabled || m_settingsWatcher)
    {
        return;
    }

    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path{ m_settingsFilePath }.parent_path(), ec);
    if (ec)
    {
        Logger::warn(L"Failed to ensure settings directory exists before starting FileWatcher: {}", ec.value());
        return;
    }

    m_settingsWatcher = std::make_unique<FileWatcher>(m_settingsFilePath, [this]() {
        on_settings_file_changed();
    });
}

void PowerPreviewModule::stop_settings_watcher()
{
    std::unique_ptr<FileWatcher> watcherToDestroy;
    {
        std::lock_guard lock(m_settingsMutex);
        watcherToDestroy = std::move(m_settingsWatcher);
    }

    // Destroy outside m_settingsMutex to avoid deadlock with an in-flight watcher callback.
    watcherToDestroy.reset();
}

void PowerPreviewModule::on_settings_file_changed()
{
    if (m_suppressWatcher.load())
    {
        return;
    }

    try
    {
        std::lock_guard lock(m_settingsMutex);
        if (!m_enabled)
        {
            return;
        }

        const auto currentWrite = get_settings_write_time();
        if (currentWrite.has_value() && m_lastSelfWriteTime.has_value() &&
            currentWrite->dwHighDateTime == m_lastSelfWriteTime->dwHighDateTime &&
            currentWrite->dwLowDateTime == m_lastSelfWriteTime->dwLowDateTime)
        {
            return;
        }

        Logger::info(L"Detected external edit to File Explorer settings file; reloading");
        auto settings = PowerToysSettings::PowerToyValues::load_from_settings_file(get_key());
        apply_settings(settings, true);
    }
    catch (std::exception const& e)
    {
        Logger::warn("Failed to reload File Explorer settings after file change: {}", e.what());
    }
    catch (winrt::hresult_error const& e)
    {
        Logger::warn(L"Failed to reload File Explorer settings after file change: {}", e.message().c_str());
    }
}

// Function to warn the user that PowerToys needs to run as administrator for changes to take effect
void PowerPreviewModule::show_update_warning_message()
{
    using namespace notifications;
    if (is_toast_disabled(PreviewModulesDontShowAgainRegistryPath, PreviewModulesDisableIntervalInDays))
    {
        return;
    }

    std::vector<action_t> actions = {
        link_button{ GET_RESOURCE_STRING(IDS_FILEEXPLORER_ADMIN_RESTART_WARNING_OPEN_SETTINGS),
                     L"powertoys://open_settings/" },
        link_button{ GET_RESOURCE_STRING(IDS_FILEEXPLORER_ADMIN_RESTART_WARNING_DONT_SHOW_AGAIN),
                     L"powertoys://couldnt_toggle_powerpreview_modules_disable/" }
    };
    show_toast_with_activations(GET_RESOURCE_STRING(IDS_FILEEXPLORER_ADMIN_RESTART_WARNING_DESCRIPTION),
                                GET_RESOURCE_STRING(IDS_FILEEXPLORER_ADMIN_RESTART_WARNING_TITLE),
                                {},
                                std::move(actions));
}

void PowerPreviewModule::apply_settings(const PowerToysSettings::PowerToyValues& settings, bool defaultMissingToTrue)
{
    bool notifyShell = false;

    for (auto& fileExplorerModule : m_fileExplorerModules)
    {
        const auto toggle = settings.get_bool_value(fileExplorerModule.settingName);
        const auto gpo_rule = fileExplorerModule.checkModuleGPOEnabledRuleFunction();
        const auto gpo_is_configured = gpo_rule == powertoys_gpo::gpo_rule_configured_enabled || gpo_rule == powertoys_gpo::gpo_rule_configured_disabled;

        if (gpo_rule == powertoys_gpo::gpo_rule_configured_unavailable)
        {
            Logger::warn(L"Couldn't read the gpo rule for Power Preview module {}", fileExplorerModule.settingName);
        }
        if (gpo_rule == powertoys_gpo::gpo_rule_configured_wrong_value)
        {
            Logger::warn(L"gpo rule for Power Preview module {} is set to an unknown value", fileExplorerModule.settingName);
        }

        // Skip if no value was provided and caller does not want missing toggles defaulted on.
        if (!toggle.has_value() && !gpo_is_configured && !defaultMissingToTrue)
        {
            continue;
        }

        bool module_new_state = toggle.value_or(true);
        if (gpo_is_configured)
        {
            // gpo rule overrides settings state
            module_new_state = gpo_rule == powertoys_gpo::gpo_rule_configured_enabled;
        }

        // Skip if no need to update
        const bool wasApplied = fileExplorerModule.registryChanges.isApplied();
        if (module_new_state == wasApplied)
        {
            continue;
        }

        // (Un)Apply registry changes depending on the new setting value
        const bool updated = module_new_state ? fileExplorerModule.registryChanges.apply() : fileExplorerModule.registryChanges.unApply();

        if (updated)
        {
            notifyShell = true;
            Trace::PowerPreviewSettingsUpdated(fileExplorerModule.settingName.c_str(), wasApplied, module_new_state, true);
        }
        else
        {
            Logger::error(L"Couldn't {} file explorer module {} during apply_settings", module_new_state ? L"enable" : L"disable", fileExplorerModule.settingName);
            Trace::PowerPreviewSettingsUpdateFailed(fileExplorerModule.settingName.c_str(), wasApplied, module_new_state, true);
        }
    }
    if (notifyShell)
    {
        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    }
}
