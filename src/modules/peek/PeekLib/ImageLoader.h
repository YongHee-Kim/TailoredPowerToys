#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace peek
{
    struct ImageFrame
    {
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t delayMs = 100;
        std::vector<uint8_t> rgbaPixels;
    };

    struct LoadedImage
    {
        bool ok = false;
        uint32_t originalWidth = 0;
        uint32_t originalHeight = 0;
        std::wstring formatLabel;
        std::vector<ImageFrame> frames;
        std::wstring error;
    };

    LoadedImage LoadImageRgba(const std::filesystem::path& path, uint32_t maxDim = 4096);
}
