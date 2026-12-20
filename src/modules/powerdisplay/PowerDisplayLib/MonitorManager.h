// Copyright (c) Microsoft Corporation
// The Microsoft Corporation licenses this file to you under the MIT license.
// See the LICENSE file in the project root for more information.

#pragma once

#include "DisplayModels.h"
#include "PowerDisplaySettings.h"
#include <Windows.h>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace PowerDisplayCore
{
    class MonitorManager
    {
    public:
        MonitorManager() = default;
        ~MonitorManager() noexcept;

        std::vector<MonitorState> DiscoverMonitors(bool maxCompatibilityMode);
        bool SetBrightness(const std::wstring& monitorId, int percent);
        bool SetContrast(const std::wstring& monitorId, int percent);
        bool SetVolume(const std::wstring& monitorId, int percent);
        bool SetVcpRaw(const std::wstring& monitorId, uint8_t vcpCode, uint32_t rawValue);
        void ApplyProfile(const PowerDisplayProfile& profile);
        std::vector<MonitorState> GetCachedMonitors() const;

    private:
        struct MonitorEntry
        {
            MonitorState state;
            HMONITOR hMonitor = nullptr;
            size_t physicalIndex = 0;
            std::wstring wmiInstanceName;
        };

        bool SetScaledVcp(const std::wstring& monitorId, uint8_t vcpCode, int percent);
        static VcpFeatureState* FindFeature(MonitorState& state, uint8_t vcpCode) noexcept;
        static const VcpFeatureState* FindFeature(const MonitorState& state, uint8_t vcpCode) noexcept;

        mutable std::mutex m_mutex;
        std::vector<MonitorEntry> m_entries;
    };
}
