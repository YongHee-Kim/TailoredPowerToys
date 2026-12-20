// Copyright (c) Microsoft Corporation
// The Microsoft Corporation licenses this file to you under the MIT license.
// See the LICENSE file in the project root for more information.

#pragma once

#include "DisplayModels.h"
#include "MccsCapabilitiesParser.h"
#include <Windows.h>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace PowerDisplayCore
{
    struct DdcPhysicalMonitorInfo
    {
        std::wstring description;
        std::wstring capabilitiesString;
        ParsedCapabilities capabilities;
        std::vector<VcpFeatureState> features;
        bool hasAnySupportedVcp = false;
    };

    class DdcController
    {
    public:
        static std::vector<DdcPhysicalMonitorInfo> QueryMonitor(HMONITOR hMonitor, bool maxCompatibilityMode);

        static bool GetVcpFeature(HANDLE physicalMonitor, uint8_t vcpCode, uint32_t& currentValue, uint32_t& maxValue) noexcept;
        static bool SetVcpFeature(HANDLE physicalMonitor, uint8_t vcpCode, uint32_t value) noexcept;

        static bool GetVcpFeatureForMonitor(HMONITOR hMonitor, size_t physicalMonitorIndex, uint8_t vcpCode, uint32_t& currentValue, uint32_t& maxValue) noexcept;
        static bool SetVcpFeatureForMonitor(HMONITOR hMonitor, size_t physicalMonitorIndex, uint8_t vcpCode, uint32_t value) noexcept;

        // Destroys all cached physical monitor handles (call before full rediscovery / on shutdown).
        static void ReleaseCachedHandles() noexcept;
    };
}
