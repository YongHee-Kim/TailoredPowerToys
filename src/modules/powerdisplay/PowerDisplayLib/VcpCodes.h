// Copyright (c) Microsoft Corporation
// The Microsoft Corporation licenses this file to you under the MIT license.
// See the LICENSE file in the project root for more information.

#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace PowerDisplayCore
{
    inline constexpr uint8_t kVcpBrightness = 0x10;
    inline constexpr uint8_t kVcpContrast = 0x12;
    inline constexpr uint8_t kVcpColorPreset = 0x14;
    inline constexpr uint8_t kVcpInputSource = 0x60;
    inline constexpr uint8_t kVcpVolume = 0x62;
    inline constexpr uint8_t kVcpPowerMode = 0xD6;

    std::wstring_view GetVcpCodeName(uint8_t code) noexcept;
    std::wstring GetVcpValueName(uint8_t code, uint32_t value);

    int NormalizeToPercent(uint32_t value, uint32_t maxValue) noexcept;
    uint32_t ScaleFromPercent(int percent, uint32_t maxValue) noexcept;
}
