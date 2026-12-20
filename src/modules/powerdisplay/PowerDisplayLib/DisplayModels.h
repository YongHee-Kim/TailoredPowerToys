// Copyright (c) Microsoft Corporation
// The Microsoft Corporation licenses this file to you under the MIT license.
// See the LICENSE file in the project root for more information.

#pragma once

#include <Windows.h>
#include <cstdint>
#include <string>
#include <vector>

namespace PowerDisplayCore
{
    enum class MonitorBackend
    {
        Unknown = 0,
        DdcCi = 1,
        Wmi = 2
    };

    struct VcpFeatureState
    {
        uint8_t code = 0;
        bool supported = false;
        uint32_t currentValue = 0;
        uint32_t maxValue = 100;
        std::vector<uint32_t> discreteValues;
    };

    struct MonitorState
    {
        std::wstring id;               // Stable EDID/device-path ID (fallback: deviceName)
        std::wstring friendlyName;     // Friendly name from QueryDisplayConfig
        std::wstring deviceName;       // e.g. \\.\DISPLAY1
        int displayIndex = 0;          // 1-based user-facing index (#1, #2, ...)
        bool isPrimary = false;
        RECT monitorRect{};
        RECT workRect{};
        MonitorBackend backend = MonitorBackend::Unknown;
        std::wstring capabilitiesString;
        VcpFeatureState brightness{ 0x10 };
        VcpFeatureState contrast{ 0x12 };
        VcpFeatureState volume{ 0x62 };
        VcpFeatureState colorPreset{ 0x14 };
        VcpFeatureState inputSource{ 0x60 };
        VcpFeatureState powerMode{ 0xD6 };
        std::vector<uint8_t> supportedVcpCodes;
    };
}
