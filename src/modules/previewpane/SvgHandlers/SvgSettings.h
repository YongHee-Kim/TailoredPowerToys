#pragma once

#include <cstdint>
#include <filesystem>
#include <string_view>

enum class SvgBackgroundMode : int
{
    Default = 0,
    Solid = 1,
    Checkered = 2,
};

enum class SvgCheckeredShade : int
{
    Light = 0,
    Dark = 1,
};

struct SvgSettings
{
    SvgBackgroundMode backgroundMode{ SvgBackgroundMode::Default };
    uint32_t solidColorRgb{ 0xFFFFFFu }; // 0x00RRGGBB
    SvgCheckeredShade checkeredShade{ SvgCheckeredShade::Light };
};

bool ParseHexColorRgb(std::string_view hex, uint32_t& outRgb) noexcept;
SvgSettings ParseSvgSettingsJson(std::string_view jsonText) noexcept;
std::filesystem::path GetDefaultSvgSettingsPath();
SvgSettings LoadSvgSettingsFromFile(const std::filesystem::path& path);
