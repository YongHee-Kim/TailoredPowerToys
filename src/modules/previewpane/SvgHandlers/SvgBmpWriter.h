#pragma once

#include <cstdint>
#include <filesystem>
#include <span>

bool WriteSvgBmp32(
    const std::filesystem::path& path,
    uint32_t width,
    uint32_t height,
    std::span<const uint8_t> bgraPixels,
    uint32_t stride) noexcept;
