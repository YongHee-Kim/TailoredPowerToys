#pragma once

#include <cstdint>
#include <filesystem>

namespace pdf_handlers
{
    // Writes a classic 40-byte BITMAPINFOHEADER 32-bit bottom-up BGRA BMP (BI_RGB).
    bool WriteBmp32(
        const std::filesystem::path& path,
        uint32_t width,
        uint32_t height,
        const uint8_t* bgraPixels,
        uint32_t stride) noexcept;
}
