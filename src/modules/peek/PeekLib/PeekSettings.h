#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace peek
{
    struct HotkeyConfig
    {
        bool win = false;
        bool ctrl = true;
        bool alt = false;
        bool shift = false;
        uint32_t code = 0x20; // VK_SPACE

        bool operator==(const HotkeyConfig&) const = default;
    };

    struct PeekSettings
    {
        bool alwaysOnTop = false;
        bool showTaskbarIcon = false;
        bool closeAfterLosingFocus = false;
        bool confirmFileDelete = true;
        bool showFilePreviewTooltip = false;
        HotkeyConfig activationShortcut{};

        std::wstring rawJson;

        bool operator==(const PeekSettings& other) const noexcept
        {
            return alwaysOnTop == other.alwaysOnTop &&
                showTaskbarIcon == other.showTaskbarIcon &&
                closeAfterLosingFocus == other.closeAfterLosingFocus &&
                confirmFileDelete == other.confirmFileDelete &&
                showFilePreviewTooltip == other.showFilePreviewTooltip &&
                activationShortcut == other.activationShortcut;
        }
    };

    std::filesystem::path GetDefaultSettingsPath();
    PeekSettings ParseSettingsJson(std::wstring_view jsonText);
    std::wstring SerializeSettingsJson(const PeekSettings& settings);
    PeekSettings LoadSettings(const std::filesystem::path& path);
    bool SaveSettings(const std::filesystem::path& path, const PeekSettings& settings);
}
