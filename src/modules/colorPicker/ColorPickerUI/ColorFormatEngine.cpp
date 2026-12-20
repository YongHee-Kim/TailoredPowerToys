#include "pch.h"
#include "ColorFormatEngine.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ColorPickerCore
{
    namespace
    {
        struct NamedColor
        {
            const char* name;
            uint8_t r;
            uint8_t g;
            uint8_t b;
        };

        constexpr std::array<NamedColor, 56> kNamedColors{ {
            { "Black", 0, 0, 0 },
            { "White", 255, 255, 255 },
            { "Red", 255, 0, 0 },
            { "Lime", 0, 255, 0 },
            { "Blue", 0, 0, 255 },
            { "Yellow", 255, 255, 0 },
            { "Cyan", 0, 255, 255 },
            { "Magenta", 255, 0, 255 },
            { "Silver", 192, 192, 192 },
            { "Gray", 128, 128, 128 },
            { "Maroon", 128, 0, 0 },
            { "Olive", 128, 128, 0 },
            { "Green", 0, 128, 0 },
            { "Purple", 128, 0, 128 },
            { "Teal", 0, 128, 128 },
            { "Navy", 0, 0, 128 },
            { "DarkRed", 139, 0, 0 },
            { "DarkGreen", 0, 100, 0 },
            { "DarkBlue", 0, 0, 139 },
            { "DarkGray", 169, 169, 169 },
            { "LightGray", 211, 211, 211 },
            { "Charcoal", 54, 69, 79 },
            { "Orange", 255, 165, 0 },
            { "DarkOrange", 255, 140, 0 },
            { "Gold", 255, 215, 0 },
            { "Amber", 255, 191, 0 },
            { "Coral", 255, 127, 80 },
            { "Tomato", 255, 99, 71 },
            { "Salmon", 250, 128, 114 },
            { "Crimson", 220, 20, 60 },
            { "Pink", 255, 192, 203 },
            { "HotPink", 255, 105, 180 },
            { "DeepPink", 255, 20, 147 },
            { "Khaki", 240, 230, 140 },
            { "Beige", 245, 245, 220 },
            { "Ivory", 255, 255, 240 },
            { "Brown", 165, 42, 42 },
            { "SaddleBrown", 139, 69, 19 },
            { "Chocolate", 210, 105, 30 },
            { "Tan", 210, 180, 140 },
            { "Violet", 238, 130, 238 },
            { "Plum", 221, 160, 221 },
            { "Orchid", 218, 112, 214 },
            { "Indigo", 75, 0, 130 },
            { "DarkViolet", 148, 0, 211 },
            { "Lavender", 230, 230, 250 },
            { "SkyBlue", 135, 206, 235 },
            { "LightBlue", 173, 216, 230 },
            { "DeepSkyBlue", 0, 191, 255 },
            { "DodgerBlue", 30, 144, 255 },
            { "RoyalBlue", 65, 105, 225 },
            { "SteelBlue", 70, 130, 180 },
            { "CornflowerBlue", 100, 149, 237 },
            { "SlateBlue", 106, 90, 205 },
            { "Turquoise", 64, 224, 208 },
            { "SeaGreen", 46, 139, 87 },
        } };

        double ComputeHue(double rNorm, double gNorm, double bNorm, double cmax, double delta)
        {
            if (delta <= 1e-12)
            {
                return 0.0;
            }

            double hue = 0.0;
            if (cmax == rNorm)
            {
                hue = 60.0 * std::fmod((gNorm - bNorm) / delta, 6.0);
            }
            else if (cmax == gNorm)
            {
                hue = 60.0 * (((bNorm - rNorm) / delta) + 2.0);
            }
            else
            {
                hue = 60.0 * (((rNorm - gNorm) / delta) + 4.0);
            }

            if (hue < 0.0)
            {
                hue += 360.0;
            }

            return hue;
        }

        bool IsKnownFormatter(char ch) noexcept
        {
            switch (ch)
            {
            case 'b':
            case 'h':
            case 'H':
            case 'x':
            case 'X':
            case 'f':
            case 'F':
            case 'p':
            case 'i':
            case 's':
                return true;
            default:
                return false;
            }
        }

        std::string FormatInt(double val)
        {
            const long long rounded = std::llround(val);
            return std::to_string(rounded == 0 ? 0LL : rounded);
        }

        std::string FormatHexDigit(int val, bool upper)
        {
            const int clamped = std::clamp(val, 0, 255) / 16;
            const char* digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
            return std::string(1, digits[clamped]);
        }

        std::string FormatHexByte(int val, bool upper)
        {
            const int clamped = std::clamp(val, 0, 255);
            const char* digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
            std::string out(2, '0');
            out[0] = digits[(clamped >> 4) & 0xF];
            out[1] = digits[clamped & 0xF];
            return out;
        }

        std::string FormatHexInteger(uint32_t val, bool upper)
        {
            const char* digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
            std::string out(6, '0');
            for (int shift = 20, idx = 0; shift >= 0; shift -= 4, ++idx)
            {
                out[static_cast<size_t>(idx)] = digits[(val >> shift) & 0xF];
            }
            return out;
        }

        std::string FormatFloat(double val, bool leadingZero)
        {
            double rounded = std::round(val * 100.0) / 100.0;
            if (rounded == 0.0)
            {
                return "0";
            }

            std::array<char, 64> buf{};
            auto [ptr, ec] = std::to_chars(buf.data(), buf.data() + buf.size(), rounded, std::chars_format::fixed, 2);
            if (ec != std::errc{})
            {
                return "0";
            }

            std::string out(buf.data(), static_cast<size_t>(ptr - buf.data()));
            if (out.find('.') != std::string::npos)
            {
                while (!out.empty() && out.back() == '0')
                {
                    out.pop_back();
                }
                if (!out.empty() && out.back() == '.')
                {
                    out.pop_back();
                }
            }

            if (out == "-0")
            {
                return "0";
            }

            if (!leadingZero)
            {
                if (out.starts_with("0."))
                {
                    out.erase(0, 1);
                }
                else if (out.starts_with("-0."))
                {
                    out.erase(1, 1);
                }
            }

            return out;
        }

        enum class ParamKind
        {
            ByteChannel,    // value in [0, 255]
            UnitPercent,    // value in [0, 1], default 'p'
            HueDegrees,     // value in [0, 360], default 'i' (Hu) or 'f' (Oh)
            CieXyz,         // value already in [0, ~109], default 'f'
            CieLab,         // L in [0, 100], a/b in [-128, 128], default 'f'
            OklabUnit,      // value in ~[-0.5, 1.0], default 'f'
            IntegerValue,   // Dr / Dv
        };

        std::string FormatNumericParam(double value, ParamKind kind, char fmt, char defaultFmt)
        {
            const char activeFmt = (fmt == '\0' || fmt == 's') ? defaultFmt : fmt;

            switch (kind)
            {
            case ParamKind::ByteChannel:
            {
                const int byteVal = std::clamp(static_cast<int>(std::llround(value)), 0, 255);
                const double norm = static_cast<double>(byteVal) / 255.0;
                switch (activeFmt)
                {
                case 'b':
                case 'i':
                    return std::to_string(byteVal);
                case 'h':
                    return FormatHexDigit(byteVal, false);
                case 'H':
                    return FormatHexDigit(byteVal, true);
                case 'x':
                    return FormatHexByte(byteVal, false);
                case 'X':
                    return FormatHexByte(byteVal, true);
                case 'f':
                    return FormatFloat(norm, true);
                case 'F':
                    return FormatFloat(norm, false);
                case 'p':
                    return FormatInt(norm * 100.0);
                default:
                    return std::to_string(byteVal);
                }
            }
            case ParamKind::UnitPercent:
            {
                const double clamped = std::clamp(value, 0.0, 1.0);
                const int byteVal = std::clamp(static_cast<int>(std::llround(clamped * 255.0)), 0, 255);
                switch (activeFmt)
                {
                case 'b':
                    return std::to_string(byteVal);
                case 'h':
                    return FormatHexDigit(byteVal, false);
                case 'H':
                    return FormatHexDigit(byteVal, true);
                case 'x':
                    return FormatHexByte(byteVal, false);
                case 'X':
                    return FormatHexByte(byteVal, true);
                case 'f':
                    return FormatFloat(clamped, true);
                case 'F':
                    return FormatFloat(clamped, false);
                case 'p':
                case 'i':
                default:
                    return FormatInt(clamped * 100.0);
                }
            }
            case ParamKind::HueDegrees:
            {
                const double norm = std::clamp(value / 360.0, 0.0, 1.0);
                const int byteVal = std::clamp(static_cast<int>(std::llround(norm * 255.0)), 0, 255);
                switch (activeFmt)
                {
                case 'b':
                    return std::to_string(byteVal);
                case 'h':
                    return FormatHexDigit(byteVal, false);
                case 'H':
                    return FormatHexDigit(byteVal, true);
                case 'x':
                    return FormatHexByte(byteVal, false);
                case 'X':
                    return FormatHexByte(byteVal, true);
                case 'f':
                    return FormatFloat(value, true);
                case 'F':
                    return FormatFloat(value, false);
                case 'p':
                    return FormatInt(norm * 100.0);
                case 'i':
                default:
                    return FormatInt(value);
                }
            }
            case ParamKind::CieXyz:
            {
                const int byteVal = std::clamp(static_cast<int>(std::llround((value / 100.0) * 255.0)), 0, 255);
                switch (activeFmt)
                {
                case 'b':
                    return std::to_string(byteVal);
                case 'h':
                    return FormatHexDigit(byteVal, false);
                case 'H':
                    return FormatHexDigit(byteVal, true);
                case 'x':
                    return FormatHexByte(byteVal, false);
                case 'X':
                    return FormatHexByte(byteVal, true);
                case 'F':
                    return FormatFloat(value, false);
                case 'p':
                case 'i':
                    return FormatInt(value);
                case 'f':
                default:
                    return FormatFloat(value, true);
                }
            }
            case ParamKind::CieLab:
            {
                const int byteVal = std::clamp(static_cast<int>(std::llround((value / 100.0) * 255.0)), 0, 255);
                switch (activeFmt)
                {
                case 'b':
                    return std::to_string(byteVal);
                case 'h':
                    return FormatHexDigit(byteVal, false);
                case 'H':
                    return FormatHexDigit(byteVal, true);
                case 'x':
                    return FormatHexByte(byteVal, false);
                case 'X':
                    return FormatHexByte(byteVal, true);
                case 'F':
                    return FormatFloat(value, false);
                case 'p':
                case 'i':
                    return FormatInt(value);
                case 'f':
                default:
                    return FormatFloat(value, true);
                }
            }
            case ParamKind::OklabUnit:
            {
                const int byteVal = std::clamp(static_cast<int>(std::llround(value * 255.0)), 0, 255);
                switch (activeFmt)
                {
                case 'b':
                    return std::to_string(byteVal);
                case 'h':
                    return FormatHexDigit(byteVal, false);
                case 'H':
                    return FormatHexDigit(byteVal, true);
                case 'x':
                    return FormatHexByte(byteVal, false);
                case 'X':
                    return FormatHexByte(byteVal, true);
                case 'F':
                    return FormatFloat(value, false);
                case 'p':
                    return FormatInt(value * 100.0);
                case 'i':
                    return FormatInt(value);
                case 'f':
                default:
                    return FormatFloat(value, true);
                }
            }
            case ParamKind::IntegerValue:
            {
                const uint32_t intVal = static_cast<uint32_t>(std::max(0.0, value));
                switch (activeFmt)
                {
                case 'x':
                    return FormatHexInteger(intVal, false);
                case 'X':
                    return FormatHexInteger(intVal, true);
                default:
                    return std::to_string(intVal);
                }
            }
            }

            return "0";
        }

        std::optional<uint8_t> ParseByteSegment(std::string_view segment) noexcept
        {
            if (segment.empty())
            {
                return std::nullopt;
            }

            int value = 0;
            const char* begin = segment.data();
            const char* end = segment.data() + segment.size();
            const auto [ptr, ec] = std::from_chars(begin, end, value, 10);
            if (ec != std::errc{} || ptr != end || value < 0 || value > 255)
            {
                return std::nullopt;
            }

            return static_cast<uint8_t>(value);
        }

        struct ColorValuesCache
        {
            RgbColor rgb;
            CmykColor cmyk;
            HsvColor hsv;
            HsiColor hsi;
            HslColor hsl;
            HwbColor hwb;
            NaturalColor ncol;
            CieXyzColor xyz;
            CieLabColor lab;
            OklabColor oklab;
            OklchColor oklch;
            std::string name;

            explicit ColorValuesCache(RgbColor color) :
                rgb(color),
                cmyk(ConvertToCMYKColor(color)),
                hsv(ConvertToHSVColor(color)),
                hsi(ConvertToHSIColor(color)),
                hsl(ConvertToHSLColor(color)),
                hwb(ConvertToHWBColor(color)),
                ncol(ConvertToNaturalColor(color)),
                xyz(ConvertToCIEXYZColor(color)),
                lab(ConvertToCIELABColor(color)),
                oklab(ConvertToOklabColor(color)),
                oklch(ConvertToOklchColor(color)),
                name(GetColorName(color))
            {
            }
        };

        std::optional<std::string> ResolveToken(
            std::string_view code,
            char fmt,
            const ColorValuesCache& cache,
            bool& consumedFormatter)
        {
            consumedFormatter = false;
            auto useFmt = [&]() {
                if (fmt != '\0')
                {
                    consumedFormatter = true;
                }
                return fmt;
            };

            if (code == "Na")
            {
                if (fmt == 's')
                {
                    consumedFormatter = true;
                }
                return cache.name;
            }
            if (code == "Hn")
            {
                if (fmt == 's')
                {
                    consumedFormatter = true;
                }
                return cache.ncol.hueName;
            }

            if (code == "Re")
            {
                return FormatNumericParam(cache.rgb.r, ParamKind::ByteChannel, useFmt(), 'b');
            }
            if (code == "Gr")
            {
                return FormatNumericParam(cache.rgb.g, ParamKind::ByteChannel, useFmt(), 'b');
            }
            if (code == "Bl")
            {
                return FormatNumericParam(cache.rgb.b, ParamKind::ByteChannel, useFmt(), 'b');
            }
            if (code == "Al")
            {
                return FormatNumericParam(cache.rgb.a, ParamKind::ByteChannel, useFmt(), 'b');
            }
            if (code == "Cy")
            {
                return FormatNumericParam(cache.cmyk.c, ParamKind::UnitPercent, useFmt(), 'p');
            }
            if (code == "Ma")
            {
                return FormatNumericParam(cache.cmyk.m, ParamKind::UnitPercent, useFmt(), 'p');
            }
            if (code == "Ye")
            {
                return FormatNumericParam(cache.cmyk.y, ParamKind::UnitPercent, useFmt(), 'p');
            }
            if (code == "Bk")
            {
                return FormatNumericParam(cache.cmyk.k, ParamKind::UnitPercent, useFmt(), 'p');
            }
            if (code == "Hu")
            {
                return FormatNumericParam(cache.hsl.h, ParamKind::HueDegrees, useFmt(), 'i');
            }
            if (code == "Si")
            {
                return FormatNumericParam(cache.hsi.s, ParamKind::UnitPercent, useFmt(), 'p');
            }
            if (code == "Sl")
            {
                return FormatNumericParam(cache.hsl.s, ParamKind::UnitPercent, useFmt(), 'p');
            }
            if (code == "Sb")
            {
                return FormatNumericParam(cache.hsv.s, ParamKind::UnitPercent, useFmt(), 'p');
            }
            if (code == "Br" || code == "Va")
            {
                return FormatNumericParam(cache.hsv.v, ParamKind::UnitPercent, useFmt(), 'p');
            }
            if (code == "In")
            {
                return FormatNumericParam(cache.hsi.i, ParamKind::UnitPercent, useFmt(), 'p');
            }
            if (code == "Ll")
            {
                return FormatNumericParam(cache.hsl.l, ParamKind::UnitPercent, useFmt(), 'p');
            }
            if (code == "Wh")
            {
                return FormatNumericParam(cache.hwb.w, ParamKind::UnitPercent, useFmt(), 'p');
            }
            if (code == "Bn")
            {
                return FormatNumericParam(cache.hwb.b, ParamKind::UnitPercent, useFmt(), 'p');
            }
            if (code == "Lc")
            {
                return FormatNumericParam(cache.lab.l, ParamKind::CieLab, useFmt(), 'f');
            }
            if (code == "Ca")
            {
                return FormatNumericParam(cache.lab.a, ParamKind::CieLab, useFmt(), 'f');
            }
            if (code == "Cb")
            {
                return FormatNumericParam(cache.lab.b, ParamKind::CieLab, useFmt(), 'f');
            }
            if (code == "Lo")
            {
                return FormatNumericParam(cache.oklab.l, ParamKind::OklabUnit, useFmt(), 'f');
            }
            if (code == "Oa")
            {
                return FormatNumericParam(cache.oklab.a, ParamKind::OklabUnit, useFmt(), 'f');
            }
            if (code == "Ob")
            {
                return FormatNumericParam(cache.oklab.b, ParamKind::OklabUnit, useFmt(), 'f');
            }
            if (code == "Oc")
            {
                return FormatNumericParam(cache.oklch.c, ParamKind::OklabUnit, useFmt(), 'f');
            }
            if (code == "Oh")
            {
                return FormatNumericParam(cache.oklch.h, ParamKind::HueDegrees, useFmt(), 'f');
            }
            if (code == "Xv")
            {
                return FormatNumericParam(cache.xyz.x * 100.0, ParamKind::CieXyz, useFmt(), 'f');
            }
            if (code == "Yv")
            {
                return FormatNumericParam(cache.xyz.y * 100.0, ParamKind::CieXyz, useFmt(), 'f');
            }
            if (code == "Zv")
            {
                return FormatNumericParam(cache.xyz.z * 100.0, ParamKind::CieXyz, useFmt(), 'f');
            }
            if (code == "Dr")
            {
                const uint32_t dr = (static_cast<uint32_t>(cache.rgb.r) * 65536u) +
                                    (static_cast<uint32_t>(cache.rgb.g) * 256u) +
                                    static_cast<uint32_t>(cache.rgb.b);
                return FormatNumericParam(static_cast<double>(dr), ParamKind::IntegerValue, useFmt(), 'i');
            }
            if (code == "Dv")
            {
                const uint32_t dv = static_cast<uint32_t>(cache.rgb.r) +
                                    (static_cast<uint32_t>(cache.rgb.g) * 256u) +
                                    (static_cast<uint32_t>(cache.rgb.b) * 65536u);
                return FormatNumericParam(static_cast<double>(dv), ParamKind::IntegerValue, useFmt(), 'i');
            }

            return std::nullopt;
        }
    }

    const std::vector<DefaultColorFormat>& GetDefaultColorFormats()
    {
        static const std::vector<DefaultColorFormat> kDefaults{
            { "HEX", true, "%Rex%Grx%Blx" },
            { "RGB", true, "rgb(%Re, %Gr, %Bl)" },
            { "HSL", true, "hsl(%Hu, %Sl%, %Ll%)" },
            { "HSV", false, "hsv(%Hu, %Sb%, %Va%)" },
            { "CMYK", false, "cmyk(%Cy%, %Ma%, %Ye%, %Bk%)" },
            { "HSB", false, "hsb(%Hu, %Sb%, %Br%)" },
            { "HSI", false, "hsi(%Hu, %Si%, %In%)" },
            { "HWB", false, "hwb(%Hu, %Wh%, %Bn%)" },
            { "NCol", false, "%Hn, %Wh%, %Bn%" },
            { "CIEXYZ", false, "XYZ(%Xv, %Yv, %Zv)" },
            { "CIELAB", false, "CIELab(%Lc, %Ca, %Cb)" },
            { "Oklab", false, "oklab(%Lo, %Oa, %Ob)" },
            { "Oklch", false, "oklch(%Lo, %Oc, %Oh)" },
            { "VEC4", false, "(%Reff, %Grff, %Blff, 1f)" },
            { "Decimal", false, "%Dv" },
            { "HEX Int", false, "0xFF%ReX%GrX%BlX" },
        };
        return kDefaults;
    }

    CmykColor ConvertToCMYKColor(RgbColor color)
    {
        if (color.r == 0 && color.g == 0 && color.b == 0)
        {
            return { 0.0, 0.0, 0.0, 1.0 };
        }

        const double rn = static_cast<double>(color.r) / 255.0;
        const double gn = static_cast<double>(color.g) / 255.0;
        const double bn = static_cast<double>(color.b) / 255.0;

        const double k = std::min({ 1.0 - rn, 1.0 - gn, 1.0 - bn });
        const double denom = 1.0 - k;
        if (denom <= 1e-12)
        {
            return { 0.0, 0.0, 0.0, 1.0 };
        }

        return {
            (1.0 - rn - k) / denom,
            (1.0 - gn - k) / denom,
            (1.0 - bn - k) / denom,
            k,
        };
    }

    HsvColor ConvertToHSVColor(RgbColor color)
    {
        const double rn = static_cast<double>(color.r) / 255.0;
        const double gn = static_cast<double>(color.g) / 255.0;
        const double bn = static_cast<double>(color.b) / 255.0;

        const double cmax = std::max({ rn, gn, bn });
        const double cmin = std::min({ rn, gn, bn });
        const double delta = cmax - cmin;

        const double h = ComputeHue(rn, gn, bn, cmax, delta);
        const double s = (cmax <= 1e-12) ? 0.0 : (delta / cmax);
        return { h, s, cmax };
    }

    HsvColor ConvertToHSBColor(RgbColor color)
    {
        return ConvertToHSVColor(color);
    }

    HsiColor ConvertToHSIColor(RgbColor color)
    {
        const double rn = static_cast<double>(color.r) / 255.0;
        const double gn = static_cast<double>(color.g) / 255.0;
        const double bn = static_cast<double>(color.b) / 255.0;

        const double cmax = std::max({ rn, gn, bn });
        const double cmin = std::min({ rn, gn, bn });
        const double delta = cmax - cmin;

        const double h = ComputeHue(rn, gn, bn, cmax, delta);
        const double i = (rn + gn + bn) / 3.0;
        const double s = (i <= 1e-12) ? 0.0 : (1.0 - (cmin / i));
        return { h, std::clamp(s, 0.0, 1.0), std::clamp(i, 0.0, 1.0) };
    }

    HslColor ConvertToHSLColor(RgbColor color)
    {
        const double rn = static_cast<double>(color.r) / 255.0;
        const double gn = static_cast<double>(color.g) / 255.0;
        const double bn = static_cast<double>(color.b) / 255.0;

        const double cmax = std::max({ rn, gn, bn });
        const double cmin = std::min({ rn, gn, bn });
        const double delta = cmax - cmin;

        const double h = ComputeHue(rn, gn, bn, cmax, delta);
        const double l = (cmax + cmin) / 2.0;
        const double denom = 1.0 - std::abs((2.0 * l) - 1.0);
        const double s = (delta <= 1e-12 || denom <= 1e-12) ? 0.0 : (delta / denom);
        return { h, std::clamp(s, 0.0, 1.0), std::clamp(l, 0.0, 1.0) };
    }

    HwbColor ConvertToHWBColor(RgbColor color)
    {
        const double rn = static_cast<double>(color.r) / 255.0;
        const double gn = static_cast<double>(color.g) / 255.0;
        const double bn = static_cast<double>(color.b) / 255.0;

        const double cmax = std::max({ rn, gn, bn });
        const double cmin = std::min({ rn, gn, bn });
        const double delta = cmax - cmin;

        const double h = ComputeHue(rn, gn, bn, cmax, delta);
        return { h, cmin, 1.0 - cmax };
    }

    NaturalColor ConvertToNaturalColor(RgbColor color)
    {
        const HwbColor hwb = ConvertToHWBColor(color);
        constexpr std::array<char, 6> kLetters{ 'R', 'Y', 'G', 'C', 'B', 'M' };

        const double hue = std::fmod(hwb.h + 360.0, 360.0);
        size_t sector = static_cast<size_t>(std::floor(hue / 60.0)) % 6;
        int offset = static_cast<int>(std::llround(std::fmod(hue, 60.0) / 0.6));
        if (offset >= 100)
        {
            sector = (sector + 1) % 6;
            offset = 0;
        }

        return {
            std::string(1, kLetters[sector]) + std::to_string(offset),
            hwb.w,
            hwb.b,
        };
    }

    double ConvertSRGBToLinearRGB(double value)
    {
        if (value <= 0.04045)
        {
            return value / 12.92;
        }
        return std::pow((value + 0.055) / 1.055, 2.4);
    }

    CieXyzColor ConvertToCIEXYZColor(RgbColor color)
    {
        const double r = ConvertSRGBToLinearRGB(static_cast<double>(color.r) / 255.0);
        const double g = ConvertSRGBToLinearRGB(static_cast<double>(color.g) / 255.0);
        const double b = ConvertSRGBToLinearRGB(static_cast<double>(color.b) / 255.0);

        // Exact sRGB D65 matrix matching reference white (0.9504559270516717, 1.0, 1.0890577507598784)
        return {
            (0.4123907992659595 * r) + (0.3575843393838780 * g) + (0.1804807884018343 * b),
            (0.2126390058715104 * r) + (0.7151686787677560 * g) + (0.0721923153607337 * b),
            (0.01933081871559185 * r) + (0.1191947797946260 * g) + (0.9505321522496607 * b),
        };
    }

    CieLabColor ConvertToCIELABColor(RgbColor color)
    {
        constexpr double kRefX = 0.9504559270516717;
        constexpr double kRefY = 1.0;
        constexpr double kRefZ = 1.0890577507598784;
        constexpr double kDelta = 6.0 / 29.0;
        constexpr double kDelta3 = kDelta * kDelta * kDelta;
        constexpr double kLinearFactor = 1.0 / (3.0 * kDelta * kDelta);
        constexpr double kLinearOffset = 4.0 / 29.0;

        auto labF = [](double t) {
            return (t > kDelta3) ? std::cbrt(t) : ((t * kLinearFactor) + kLinearOffset);
        };

        const CieXyzColor xyz = ConvertToCIEXYZColor(color);
        const double fx = labF(xyz.x / kRefX);
        const double fy = labF(xyz.y / kRefY);
        const double fz = labF(xyz.z / kRefZ);

        return {
            (116.0 * fy) - 16.0,
            500.0 * (fx - fy),
            200.0 * (fy - fz),
        };
    }

    OklabColor ConvertToOklabColor(RgbColor color)
    {
        const double r = ConvertSRGBToLinearRGB(static_cast<double>(color.r) / 255.0);
        const double g = ConvertSRGBToLinearRGB(static_cast<double>(color.g) / 255.0);
        const double b = ConvertSRGBToLinearRGB(static_cast<double>(color.b) / 255.0);

        const double l = (0.4122214708 * r) + (0.5363325363 * g) + (0.0514459929 * b);
        const double m = (0.2119034982 * r) + (0.6806995451 * g) + (0.1073969566 * b);
        const double s = (0.0883024619 * r) + (0.2817188376 * g) + (0.6299787005 * b);

        const double lRoot = std::cbrt(l);
        const double mRoot = std::cbrt(m);
        const double sRoot = std::cbrt(s);

        return {
            (0.2104542553 * lRoot) + (0.7936177850 * mRoot) - (0.0040720468 * sRoot),
            (1.9779984951 * lRoot) - (2.4285922050 * mRoot) + (0.4505937099 * sRoot),
            (0.0259040371 * lRoot) + (0.7827717662 * mRoot) - (0.8086757660 * sRoot),
        };
    }

    OklchColor ConvertToOklchColor(RgbColor color)
    {
        const OklabColor oklab = ConvertToOklabColor(color);
        const double c = std::sqrt((oklab.a * oklab.a) + (oklab.b * oklab.b));
        double h = 0.0;
        if (c >= 1e-4)
        {
            h = std::atan2(oklab.b, oklab.a) * (180.0 / std::numbers::pi);
            if (h < 0.0)
            {
                h += 360.0;
            }
        }
        return { oklab.l, c, h };
    }

    std::string GetColorName(RgbColor color)
    {
        int bestDistSq = std::numeric_limits<int>::max();
        const char* bestName = "Black";

        for (const auto& entry : kNamedColors)
        {
            const int dr = static_cast<int>(color.r) - static_cast<int>(entry.r);
            const int dg = static_cast<int>(color.g) - static_cast<int>(entry.g);
            const int db = static_cast<int>(color.b) - static_cast<int>(entry.b);
            const int distSq = (dr * dr) + (dg * dg) + (db * db);
            if (distSq < bestDistSq)
            {
                bestDistSq = distSq;
                bestName = entry.name;
            }
        }

        return bestName;
    }

    std::string FormatColor(RgbColor color, std::string_view format)
    {
        const ColorValuesCache cache(color);
        std::string result;
        result.reserve(format.size() + 16);

        size_t i = 0;
        while (i < format.size())
        {
            if (format[i] != '%')
            {
                result.push_back(format[i]);
                ++i;
                continue;
            }

            if (i + 2 >= format.size())
            {
                result.append(format.substr(i));
                break;
            }

            const std::string_view code = format.substr(i + 1, 2);
            const char nextFmt = ((i + 3) < format.size() && IsKnownFormatter(format[i + 3])) ? format[i + 3] : '\0';
            bool consumedFmt = false;
            auto replacement = ResolveToken(code, nextFmt, cache, consumedFmt);
            if (!replacement.has_value())
            {
                result.push_back('%');
                ++i;
                continue;
            }

            result.append(*replacement);
            i += consumedFmt ? 4 : 3;
        }

        return result;
    }

    std::wstring FormatColorW(RgbColor color, std::string_view format)
    {
        const std::string narrow = FormatColor(color, format);
        return std::wstring(narrow.begin(), narrow.end());
    }

    std::optional<RgbColor> ParseHistoryColor(std::string_view text)
    {
        std::array<std::string_view, 4> parts{};
        size_t partIdx = 0;
        size_t start = 0;

        while (partIdx < 4)
        {
            const size_t sep = text.find('|', start);
            if (partIdx < 3)
            {
                if (sep == std::string_view::npos)
                {
                    return std::nullopt;
                }
                parts[partIdx] = text.substr(start, sep - start);
                start = sep + 1;
            }
            else
            {
                if (sep != std::string_view::npos)
                {
                    return std::nullopt;
                }
                parts[partIdx] = text.substr(start);
            }
            ++partIdx;
        }

        const auto a = ParseByteSegment(parts[0]);
        const auto r = ParseByteSegment(parts[1]);
        const auto g = ParseByteSegment(parts[2]);
        const auto b = ParseByteSegment(parts[3]);
        if (!a || !r || !g || !b)
        {
            return std::nullopt;
        }

        return RgbColor{ *r, *g, *b, *a };
    }

    std::string FormatHistoryColor(RgbColor color)
    {
        return std::to_string(color.a) + "|" +
               std::to_string(color.r) + "|" +
               std::to_string(color.g) + "|" +
               std::to_string(color.b);
    }

    RgbColor HslToRgb(double h, double s, double l, uint8_t alpha)
    {
        h = std::fmod(h, 360.0);
        if (h < 0.0)
        {
            h += 360.0;
        }
        s = std::clamp(s, 0.0, 1.0);
        l = std::clamp(l, 0.0, 1.0);

        const double c = (1.0 - std::abs((2.0 * l) - 1.0)) * s;
        const double x = c * (1.0 - std::abs(std::fmod(h / 60.0, 2.0) - 1.0));
        const double m = l - (c / 2.0);

        double rn = 0.0;
        double gn = 0.0;
        double bn = 0.0;
        if (h < 60.0)
        {
            rn = c;
            gn = x;
        }
        else if (h < 120.0)
        {
            rn = x;
            gn = c;
        }
        else if (h < 180.0)
        {
            gn = c;
            bn = x;
        }
        else if (h < 240.0)
        {
            gn = x;
            bn = c;
        }
        else if (h < 300.0)
        {
            rn = x;
            bn = c;
        }
        else
        {
            rn = c;
            bn = x;
        }

        return RgbColor{
            static_cast<uint8_t>(std::clamp(static_cast<int>(std::llround((rn + m) * 255.0)), 0, 255)),
            static_cast<uint8_t>(std::clamp(static_cast<int>(std::llround((gn + m) * 255.0)), 0, 255)),
            static_cast<uint8_t>(std::clamp(static_cast<int>(std::llround((bn + m) * 255.0)), 0, 255)),
            alpha,
        };
    }

    std::vector<RgbColor> GetShadeVariations(RgbColor color, int count)
    {
        if (count <= 0)
        {
            return {};
        }
        if (count == 1)
        {
            return { color };
        }

        const HslColor hsl = ConvertToHSLColor(color);
        const int mid = count / 2;
        std::vector<RgbColor> shades;
        shades.reserve(static_cast<size_t>(count));

        for (int i = 0; i < count; ++i)
        {
            if (i == mid)
            {
                shades.push_back(color);
                continue;
            }

            const double t = (static_cast<double>(i) - static_cast<double>(mid)) / static_cast<double>(mid);
            double newL = hsl.l;
            if (t < 0.0)
            {
                const double targetMin = std::max(0.06, hsl.l * 0.25);
                newL = hsl.l + (t * (hsl.l - targetMin));
            }
            else
            {
                const double targetMax = std::min(0.94, hsl.l + ((1.0 - hsl.l) * 0.8));
                newL = hsl.l + (t * (targetMax - hsl.l));
            }
            shades.push_back(HslToRgb(hsl.h, hsl.s, newL, color.a));
        }

        return shades;
    }
}
