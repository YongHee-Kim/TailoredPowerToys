#pragma once

#include "ResizeModels.h"

#include <atomic>
#include <functional>
#include <string>
#include <vector>

namespace imageresizer
{
    struct ResizeFileResult
    {
        std::wstring inputPath;
        std::wstring outputPath;
        bool succeeded = false;
        std::wstring errorMessage;
    };

    // Resizes a single image using WIC (with multi-frame GIF/TIFF support, EXIF orientation,
    // encoder options, metadata/color-context preservation or stripping, replace-with-recycle-bin,
    // and keep-date-modified). Requires COM initialized on the calling thread.
    ResizeFileResult ResizeImageFile(
        const std::wstring& inputPath,
        const std::wstring& destinationDirectory, // empty = same directory as inputPath
        const ImageResizerSettings& settings);

    // Batch helper reporting progress (completed, total, currentPath) and honoring cancellation.
    std::vector<ResizeFileResult> ResizeImageBatch(
        const std::vector<std::wstring>& inputPaths,
        const std::wstring& destinationDirectory,
        const ImageResizerSettings& settings,
        std::atomic<bool>& cancelFlag,
        const std::function<void(size_t completed, size_t total, const std::wstring& currentPath)>& onProgress);
}
