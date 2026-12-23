#include "pch.h"
#include "ResizeMath.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cwctype>

namespace imageresizer
{
    namespace
    {
        constexpr double kCmPerInch = 2.54;

        constexpr std::array<std::wstring_view, 22> kReservedNames = {
            L"CON", L"PRN", L"AUX", L"NUL",
            L"COM1", L"COM2", L"COM3", L"COM4", L"COM5", L"COM6", L"COM7", L"COM8", L"COM9",
            L"LPT1", L"LPT2", L"LPT3", L"LPT4", L"LPT5", L"LPT6", L"LPT7", L"LPT8", L"LPT9"
        };

        double ToPixels(double value, ResizeUnit unit, double dpi, uint32_t originalPx) noexcept
        {
            if (value <= 0.0 || !std::isfinite(value))
            {
                return 0.0;
            }
            const double safeDpi = (dpi > 0.0 && std::isfinite(dpi)) ? dpi : 96.0;
            switch (unit)
            {
            case ResizeUnit::Centimeter:
                return value * safeDpi / kCmPerInch;
            case ResizeUnit::Inch:
                return value * safeDpi;
            case ResizeUnit::Percent:
                return static_cast<double>(originalPx) * value / 100.0;
            case ResizeUnit::Pixel:
            default:
                return value;
            }
        }

        uint32_t ClampDim(double value) noexcept
        {
            if (!std::isfinite(value) || value < 1.0)
            {
                return 1U;
            }
            return static_cast<uint32_t>(std::llround(value));
        }

        std::wstring FormatNumber(double value)
        {
            if (!std::isfinite(value))
            {
                return L"0";
            }
            const double rounded = std::round(value);
            if (std::fabs(value - rounded) < 1e-6)
            {
                return std::to_wstring(static_cast<long long>(rounded));
            }
            std::wstring s = std::to_wstring(value);
            while (!s.empty() && s.back() == L'0')
            {
                s.pop_back();
            }
            if (!s.empty() && s.back() == L'.')
            {
                s.pop_back();
            }
            return s;
        }

        bool IsReservedDeviceName(std::wstring_view stem)
        {
            std::wstring upper;
            upper.reserve(stem.size());
            for (const wchar_t ch : stem)
            {
                upper.push_back(static_cast<wchar_t>(std::towupper(ch)));
            }
            for (const auto reserved : kReservedNames)
            {
                if (upper == reserved)
                {
                    return true;
                }
            }
            return false;
        }
    }

    ResizeDimensions CalculateResizeDimensions(
        uint32_t originalWidth,
        uint32_t originalHeight,
        double dpiX,
        double dpiY,
        const ResizeSize& target,
        bool ignoreOrientation,
        bool shrinkOnly) noexcept
    {
        ResizeDimensions out{};
        if (originalWidth == 0 || originalHeight == 0)
        {
            out.scaledWidth = std::max(1U, originalWidth);
            out.scaledHeight = std::max(1U, originalHeight);
            out.noTransformNeeded = true;
            return out;
        }

        double rawTargetW = target.width;
        double rawTargetH = target.showHeight ? target.height : 0.0;

        const bool origPortrait = originalHeight > originalWidth;
        const bool targetLandscape = rawTargetW > 0.0 && rawTargetH > 0.0 && rawTargetW > rawTargetH;
        const bool targetPortrait = rawTargetW > 0.0 && rawTargetH > 0.0 && rawTargetH > rawTargetW;
        if (ignoreOrientation && ((origPortrait && targetLandscape) || (!origPortrait && targetPortrait && originalWidth > originalHeight)))
        {
            std::swap(rawTargetW, rawTargetH);
        }

        double targetW = ToPixels(rawTargetW, target.unit, dpiX, originalWidth);
        double targetH = ToPixels(rawTargetH, target.unit, dpiY, originalHeight);

        const double origW = static_cast<double>(originalWidth);
        const double origH = static_cast<double>(originalHeight);

        if (targetW <= 0.0 && targetH <= 0.0)
        {
            out.scaledWidth = originalWidth;
            out.scaledHeight = originalHeight;
            out.noTransformNeeded = true;
            return out;
        }

        // Fill in auto dimension (0 = preserve aspect ratio).
        if (targetW <= 0.0)
        {
            targetW = origW * (targetH / origH);
        }
        else if (targetH <= 0.0)
        {
            targetH = origH * (targetW / origW);
        }

        if (target.fit == ResizeFit::Stretch)
        {
            uint32_t outW = ClampDim(targetW);
            uint32_t outH = ClampDim(targetH);
            if (shrinkOnly)
            {
                outW = std::min(outW, originalWidth);
                outH = std::min(outH, originalHeight);
            }
            out.scaledWidth = outW;
            out.scaledHeight = outH;
            out.noTransformNeeded = (outW == originalWidth && outH == originalHeight);
            return out;
        }

        if (target.fit == ResizeFit::Fit)
        {
            const double scale = std::min(targetW / origW, targetH / origH);
            if (shrinkOnly && scale >= 1.0)
            {
                out.scaledWidth = originalWidth;
                out.scaledHeight = originalHeight;
                out.noTransformNeeded = true;
                return out;
            }
            const uint32_t outW = ClampDim(origW * scale);
            const uint32_t outH = ClampDim(origH * scale);
            out.scaledWidth = outW;
            out.scaledHeight = outH;
            out.noTransformNeeded = (outW == originalWidth && outH == originalHeight);
            return out;
        }

        // ResizeFit::Fill (scale to cover, then center-crop to target box).
        double scale = std::max(targetW / origW, targetH / origH);
        uint32_t cropW = ClampDim(targetW);
        uint32_t cropH = ClampDim(targetH);
        if (shrinkOnly)
        {
            if (originalWidth <= cropW && originalHeight <= cropH)
            {
                out.scaledWidth = originalWidth;
                out.scaledHeight = originalHeight;
                out.noTransformNeeded = true;
                return out;
            }
            if (scale > 1.0)
            {
                scale = 1.0;
            }
            cropW = std::min(cropW, originalWidth);
            cropH = std::min(cropH, originalHeight);
        }

        uint32_t scaledW = std::max(cropW, ClampDim(origW * scale));
        uint32_t scaledH = std::max(cropH, ClampDim(origH * scale));
        const uint32_t cropX = (scaledW > cropW) ? (scaledW - cropW) / 2U : 0U;
        const uint32_t cropY = (scaledH > cropH) ? (scaledH - cropH) / 2U : 0U;

        out.scaledWidth = scaledW;
        out.scaledHeight = scaledH;
        if (cropW != scaledW || cropH != scaledH)
        {
            out.crop = CropBounds{ cropX, cropY, cropW, cropH };
        }
        out.noTransformNeeded = (scaledW == originalWidth && scaledH == originalHeight && !out.crop.has_value());
        return out;
    }

    std::wstring FormatOutputFileStem(
        std::wstring_view formatPattern,
        std::wstring_view originalStem,
        std::wstring_view sizeDisplayName,
        double selectedWidth,
        double selectedHeight,
        uint32_t outputWidth,
        uint32_t outputHeight)
    {
        std::wstring sanitizedSize(sizeDisplayName);
        for (wchar_t& ch : sanitizedSize)
        {
            if (ch == L'\\' || ch == L'/')
            {
                ch = L'_';
            }
        }

        const std::wstring pattern = formatPattern.empty() ? L"%1 (%2)" : std::wstring(formatPattern);
        const std::wstring selW = FormatNumber(selectedWidth);
        const std::wstring selH = FormatNumber(selectedHeight);
        const std::wstring actW = std::to_wstring(outputWidth);
        const std::wstring actH = std::to_wstring(outputHeight);

        std::wstring out;
        out.reserve(pattern.size() + originalStem.size() + sanitizedSize.size() + 16);
        for (size_t i = 0; i < pattern.size(); ++i)
        {
            if (pattern[i] == L'%' && i + 1 < pattern.size())
            {
                switch (pattern[i + 1])
                {
                case L'1': out.append(originalStem); ++i; continue;
                case L'2': out.append(sanitizedSize); ++i; continue;
                case L'3': out.append(selW); ++i; continue;
                case L'4': out.append(selH); ++i; continue;
                case L'5': out.append(actW); ++i; continue;
                case L'6': out.append(actH); ++i; continue;
                case L'%': out.push_back(L'%'); ++i; continue;
                default: break;
                }
            }
            out.push_back(pattern[i]);
        }

        for (wchar_t& ch : out)
        {
            switch (ch)
            {
            case L'\\':
            case L'/':
            case L':':
            case L'*':
            case L'?':
            case L'"':
            case L'<':
            case L'>':
            case L'|':
                ch = L'_';
                break;
            default:
                break;
            }
        }

        if (out.empty())
        {
            out = std::wstring(originalStem) + L"_resized";
        }
        if (IsReservedDeviceName(out))
        {
            out.push_back(L'_');
        }
        return out;
    }
}
