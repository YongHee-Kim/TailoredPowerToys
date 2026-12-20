// Copyright (c) Microsoft Corporation
// The Microsoft Corporation licenses this file to you under the MIT license.
// See the LICENSE file in the project root for more information.

#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace DisplayToggleCore
{
    struct HotkeyConfig
    {
        bool win = true;
        bool ctrl = true;
        bool alt = false;
        bool shift = true;
        uint32_t code = 0x44;
        std::wstring key = L"D";
    };

    struct DisplayToggleSettings
    {
        int toggleMode = 1;
        bool playSound = true;
        HotkeyConfig activationShortcut;
    };

    std::filesystem::path GetDefaultSettingsPath();

    bool WriteFileAtomically(const std::filesystem::path& path, std::string_view utf8Content);

    DisplayToggleSettings ParseSettingsJson(std::string_view utf8Json);
    std::string SerializeSettingsJson(const DisplayToggleSettings& settings, std::string_view existingUtf8Json = {});
    DisplayToggleSettings LoadSettings(const std::filesystem::path& path = GetDefaultSettingsPath());
    bool SaveSettings(const DisplayToggleSettings& settings, const std::filesystem::path& path = GetDefaultSettingsPath());
}
