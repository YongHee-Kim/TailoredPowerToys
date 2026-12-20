#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ColorPickerCore
{
    struct RgbColor
    {
        uint8_t r = 0;
        uint8_t g = 0;
        uint8_t b = 0;
        uint8_t a = 255;

        bool operator==(const RgbColor& other) const = default;
    };

    struct CmykColor
    {
        double c = 0.0;
        double m = 0.0;
        double y = 0.0;
        double k = 0.0;
    };

    struct HsvColor
    {
        double h = 0.0;
        double s = 0.0;
        double v = 0.0;
    };

    struct HsiColor
    {
        double h = 0.0;
        double s = 0.0;
        double i = 0.0;
    };

    struct HslColor
    {
        double h = 0.0;
        double s = 0.0;
        double l = 0.0;
    };

    struct HwbColor
    {
        double h = 0.0;
        double w = 0.0;
        double b = 0.0;
    };

    struct NaturalColor
    {
        std::string hueName;
        double whiteness = 0.0;
        double blackness = 0.0;
    };

    struct CieXyzColor
    {
        double x = 0.0;
        double y = 0.0;
        double z = 0.0;
    };

    struct CieLabColor
    {
        double l = 0.0;
        double a = 0.0;
        double b = 0.0;
    };

    struct OklabColor
    {
        double l = 0.0;
        double a = 0.0;
        double b = 0.0;
    };

    struct OklchColor
    {
        double l = 0.0;
        double c = 0.0;
        double h = 0.0;
    };

    struct DefaultColorFormat
    {
        const char* name = "";
        bool defaultEnabled = false;
        const char* defaultFormat = "";
    };

    const std::vector<DefaultColorFormat>& GetDefaultColorFormats();

    CmykColor ConvertToCMYKColor(RgbColor color);
    HsvColor ConvertToHSVColor(RgbColor color);
    HsvColor ConvertToHSBColor(RgbColor color);
    HsiColor ConvertToHSIColor(RgbColor color);
    HslColor ConvertToHSLColor(RgbColor color);
    HwbColor ConvertToHWBColor(RgbColor color);
    NaturalColor ConvertToNaturalColor(RgbColor color);
    double ConvertSRGBToLinearRGB(double value);
    CieXyzColor ConvertToCIEXYZColor(RgbColor color);
    CieLabColor ConvertToCIELABColor(RgbColor color);
    OklabColor ConvertToOklabColor(RgbColor color);
    OklchColor ConvertToOklchColor(RgbColor color);

    std::string GetColorName(RgbColor color);
    std::string FormatColor(RgbColor color, std::string_view format);
    std::wstring FormatColorW(RgbColor color, std::string_view format);

    std::optional<RgbColor> ParseHistoryColor(std::string_view text);
    std::string FormatHistoryColor(RgbColor color);

    RgbColor HslToRgb(double h, double s, double l, uint8_t alpha = 255);
    std::vector<RgbColor> GetShadeVariations(RgbColor color, int count = 7);
}
