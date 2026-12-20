// Copyright (c) Microsoft Corporation
// The Microsoft Corporation licenses this file to you under the MIT license.
// See the LICENSE file in the project root for more information.

#include "VcpCodes.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace PowerDisplayCore
{
    std::wstring_view GetVcpCodeName(uint8_t code) noexcept
    {
        switch (code)
        {
        case 0x02:
            return L"New Control Value";
        case 0x04:
            return L"Restore Factory Defaults";
        case 0x05:
            return L"Restore Factory Brightness/Contrast";
        case 0x08:
            return L"Restore Factory Color Defaults";
        case kVcpBrightness:
            return L"Brightness";
        case kVcpContrast:
            return L"Contrast";
        case kVcpColorPreset:
            return L"Select Color Preset";
        case 0x16:
            return L"Video Gain (Red)";
        case 0x18:
            return L"Video Gain (Green)";
        case 0x1A:
            return L"Video Gain (Blue)";
        case 0x52:
            return L"Active Control";
        case kVcpInputSource:
            return L"Input Source";
        case kVcpVolume:
            return L"Audio Speaker Volume";
        case 0x6C:
            return L"Video Black Level (Red)";
        case 0x6E:
            return L"Video Black Level (Green)";
        case 0x70:
            return L"Video Black Level (Blue)";
        case 0x86:
            return L"Display Scaling";
        case 0x87:
            return L"Sharpness";
        case 0x8D:
            return L"Audio Mute";
        case 0xAA:
            return L"Screen Orientation";
        case 0xAC:
            return L"Horizontal Frequency";
        case 0xAE:
            return L"Vertical Frequency";
        case 0xB2:
            return L"Flat Panel Sub-Pixel Layout";
        case 0xB6:
            return L"Display Technology Type";
        case 0xC0:
            return L"Display Usage Time";
        case 0xC6:
            return L"Application Enable Key";
        case 0xC8:
            return L"Display Controller ID";
        case 0xC9:
            return L"Display Firmware Level";
        case 0xCA:
            return L"OSD";
        case 0xCC:
            return L"OSD Language";
        case kVcpPowerMode:
            return L"Power Mode";
        case 0xDF:
            return L"VCP Version";
        default:
            return L"Unknown";
        }
    }

    std::wstring GetVcpValueName(uint8_t code, uint32_t value)
    {
        if (code == kVcpColorPreset)
        {
            switch (value)
            {
            case 0x01:
                return L"sRGB";
            case 0x02:
                return L"Native";
            case 0x04:
                return L"5000K";
            case 0x05:
                return L"6500K";
            case 0x06:
                return L"7500K";
            case 0x08:
                return L"9300K";
            case 0x0B:
                return L"User 1";
            case 0x0C:
                return L"User 2";
            case 0x0D:
                return L"User 3";
            default:
                break;
            }
        }
        else if (code == kVcpInputSource)
        {
            switch (value)
            {
            case 0x01:
                return L"VGA-1";
            case 0x03:
                return L"DVI-1";
            case 0x0F:
                return L"DisplayPort-1";
            case 0x10:
                return L"DisplayPort-2";
            case 0x11:
                return L"HDMI-1";
            case 0x12:
                return L"HDMI-2";
            case 0x13:
                return L"HDMI-3";
            case 0x1B:
                return L"USB-C";
            default:
                break;
            }
        }
        else if (code == kVcpPowerMode)
        {
            switch (value)
            {
            case 0x01:
                return L"On";
            case 0x04:
                return L"Standby";
            case 0x05:
                return L"Off";
            default:
                break;
            }
        }

        return std::format(L"0x{:02X}", value);
    }

    int NormalizeToPercent(uint32_t value, uint32_t maxValue) noexcept
    {
        if (maxValue == 0)
        {
            return 0;
        }
        if (value >= maxValue)
        {
            return 100;
        }

        const double percent = (static_cast<double>(value) * 100.0) / static_cast<double>(maxValue);
        const long long rounded = std::llround(percent);
        return static_cast<int>(std::clamp<long long>(rounded, 0, 100));
    }

    uint32_t ScaleFromPercent(int percent, uint32_t maxValue) noexcept
    {
        if (maxValue == 0)
        {
            return 0;
        }

        const int clamped = std::clamp(percent, 0, 100);
        if (clamped == 0)
        {
            return 0;
        }
        if (clamped == 100)
        {
            return maxValue;
        }

        const double scaled = (static_cast<double>(clamped) * static_cast<double>(maxValue)) / 100.0;
        const long long rounded = std::llround(scaled);
        return static_cast<uint32_t>(std::clamp<long long>(rounded, 0, static_cast<long long>(maxValue)));
    }
}
