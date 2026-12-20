// Copyright (c) Microsoft Corporation
// The Microsoft Corporation licenses this file to you under the MIT license.
// See the LICENSE file in the project root for more information.

#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace PowerDisplayCore
{
    struct HotkeyConfig
    {
        bool win = true;
        bool ctrl = true;
        bool alt = false;
        bool shift = true;
        uint32_t code = 0x50;
        std::wstring key = L"P";
    };

    struct PowerDisplaySettings
    {
        HotkeyConfig activationShortcut;
        int monitorRefreshDelay = 5;            // clamped [1, 30]
        int mouseWheelIncrement = 5;            // clamped [1, 25]
        int mouseWheelControlMode = 0;          // 0 = Disabled, 1 = All, 2 = Primary, 3 = CursorMonitor
        bool restoreSettingsOnStartup = false;
        bool maxCompatibilityMode = false;
        bool showSystemTrayIcon = true;
        bool showProfileSwitcher = true;
        bool showIdentifyMonitorsButton = true;
        bool linkedLevelsActive = false;
        std::vector<std::wstring> excludedFromSyncMonitorIds;
    };

    struct ProfileMonitorSetting
    {
        std::wstring monitorId;
        std::optional<int> brightness;
        std::optional<int> contrast;
        std::optional<int> volume;
        std::optional<int> colorTemperatureVcp;
    };

    struct PowerDisplayProfile
    {
        std::wstring name;
        int id = 0;
        std::vector<ProfileMonitorSetting> monitorSettings;
        std::wstring createdDate;
        std::wstring lastModified;

        bool IsValid() const noexcept;
    };

    std::filesystem::path GetPowerDisplaySettingsPath();
    std::filesystem::path GetPowerDisplayProfilesPath();

    bool WriteFileAtomically(const std::filesystem::path& path, std::string_view utf8Content);

    PowerDisplaySettings ParseSettingsJson(std::string_view utf8Json);
    std::string SerializeSettingsJson(const PowerDisplaySettings& settings, std::string_view existingUtf8Json = {});
    PowerDisplaySettings LoadPowerDisplaySettings(const std::filesystem::path& path = GetPowerDisplaySettingsPath());
    bool SavePowerDisplaySettings(const PowerDisplaySettings& settings, const std::filesystem::path& path = GetPowerDisplaySettingsPath());

    std::vector<PowerDisplayProfile> ParseProfilesJson(std::string_view utf8Json);
    std::string SerializeProfilesJson(const std::vector<PowerDisplayProfile>& profiles);
    std::vector<PowerDisplayProfile> LoadPowerDisplayProfiles(const std::filesystem::path& path = GetPowerDisplayProfilesPath());
    bool SavePowerDisplayProfiles(const std::vector<PowerDisplayProfile>& profiles, const std::filesystem::path& path = GetPowerDisplayProfilesPath());
}
