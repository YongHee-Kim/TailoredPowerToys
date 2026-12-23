#pragma once

#include "ResizeModels.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace imageresizer
{
    struct CropBounds
    {
        uint32_t x = 0;
        uint32_t y = 0;
        uint32_t width = 0;
        uint32_t height = 0;

        bool operator==(const CropBounds&) const = default;
    };

    struct ResizeDimensions
    {
        uint32_t scaledWidth = 0;
        uint32_t scaledHeight = 0;
        std::optional<CropBounds> crop;
        bool noTransformNeeded = false;

        uint32_t OutputWidth() const noexcept
        {
            return crop ? crop->width : scaledWidth;
        }
        uint32_t OutputHeight() const noexcept
        {
            return crop ? crop->height : scaledHeight;
        }
    };

    // Pure dimension math matching upstream Image Resizer (Fit / Fill / Stretch,
    // Pixel / Percent / Inch / Centimeter, IgnoreOrientation, ShrinkOnly, auto 0 width/height).
    ResizeDimensions CalculateResizeDimensions(
        uint32_t originalWidth,
        uint32_t originalHeight,
        double dpiX,
        double dpiY,
        const ResizeSize& target,
        bool ignoreOrientation,
        bool shrinkOnly) noexcept;

    // Formats base filename (without extension) using %1..%6 placeholders,
    // sanitizing illegal NTFS chars and Windows reserved device names.
    std::wstring FormatOutputFileStem(
        std::wstring_view formatPattern,
        std::wstring_view originalStem,
        std::wstring_view sizeDisplayName,
        double selectedWidth,
        double selectedHeight,
        uint32_t outputWidth,
        uint32_t outputHeight);

    // Produces a unique destination path in `directory` (appending " (1)", " (2)", ... if needed).
    // Uses `existsFn` so unit tests can run deterministically without filesystem collisions.
    template<typename ExistsFn>
    std::wstring BuildUniqueDestinationPath(
        std::wstring_view directory,
        std::wstring_view stem,
        std::wstring_view extension,
        ExistsFn&& existsFn)
    {
        std::wstring base(directory);
        if (!base.empty() && base.back() != L'\\' && base.back() != L'/')
        {
            base.push_back(L'\\');
        }
        base.append(stem);

        std::wstring candidate = base;
        candidate.append(extension);
        uint32_t counter = 1;
        while (existsFn(candidate))
        {
            candidate = base + L" (" + std::to_wstring(counter++) + L")";
            candidate.append(extension);
        }
        return candidate;
    }
}
