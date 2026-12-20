#pragma once

// WIC helpers: CF_DIB/CF_DIBV5 <-> PNG (protocol spec §8: images travel as PNG).

#include <Common.h>

#include <optional>
#include <span>

namespace mwbrt
{
    // Encodes a packed DIB (BITMAPINFOHEADER/V5 + optional palette/masks + bits) as PNG.
    std::optional<mwb::Bytes> DibToPng(std::span<const uint8_t> packedDib);
    // Decodes PNG (or any WIC-supported image) into a packed 32bpp bottom-up CF_DIB.
    std::optional<mwb::Bytes> PngToDib(std::span<const uint8_t> png);
}
