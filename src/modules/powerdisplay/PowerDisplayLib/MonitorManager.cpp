// Copyright (c) Microsoft Corporation
// The Microsoft Corporation licenses this file to you under the MIT license.
// See the LICENSE file in the project root for more information.

#include "MonitorManager.h"
#include "DdcController.h"
#include "VcpCodes.h"
#include "WmiController.h"

#include <algorithm>
#include <cwchar>
#include <cwctype>
#include <unordered_map>

namespace PowerDisplayCore
{
    namespace
    {
        struct EnumeratedMonitor
        {
            HMONITOR hMonitor = nullptr;
            std::wstring deviceName;
            RECT monitorRect{};
            RECT workRect{};
            bool isPrimary = false;
        };

        struct DisplayConfigTargetInfo
        {
            std::wstring friendlyName;
            std::wstring monitorDevicePath;
            bool isInternal = false;
        };

        BOOL CALLBACK EnumMonitorProc(HMONITOR hMonitor, HDC, LPRECT, LPARAM lParam)
        {
            auto* list = reinterpret_cast<std::vector<EnumeratedMonitor>*>(lParam);
            if (list == nullptr)
            {
                return FALSE;
            }

            MONITORINFOEXW mi{};
            mi.cbSize = sizeof(mi);
            if (GetMonitorInfoW(hMonitor, &mi))
            {
                EnumeratedMonitor info;
                info.hMonitor = hMonitor;
                info.deviceName = mi.szDevice;
                info.monitorRect = mi.rcMonitor;
                info.workRect = mi.rcWork;
                info.isPrimary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
                list->push_back(std::move(info));
            }

            return TRUE;
        }

        constexpr bool IsInternalTechnology(DISPLAYCONFIG_VIDEO_OUTPUT_TECHNOLOGY tech) noexcept
        {
            return tech == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INTERNAL ||
                   tech == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EMBEDDED ||
                   tech == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_UDI_EMBEDDED ||
                   tech == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_LVDS;
        }

        std::wstring ToLowerCopy(std::wstring_view text)
        {
            std::wstring lowered;
            lowered.reserve(text.size());
            for (const wchar_t ch : text)
            {
                lowered.push_back(static_cast<wchar_t>(std::towlower(ch)));
            }
            return lowered;
        }

        std::wstring ExtractHardwareSegment(const std::wstring& devicePath)
        {
            // Device paths look like \\?\DISPLAY#BOE091F#4&1234abcd&0&UID265988#{e6f07b5f-...}
            const std::wstring lower = ToLowerCopy(devicePath);
            const size_t prefixPos = lower.find(L"display#");
            if (prefixPos == std::wstring::npos)
            {
                return {};
            }
            const size_t idStart = prefixPos + 8;
            const size_t idEnd = lower.find(L'#', idStart);
            if (idEnd == std::wstring::npos || idEnd <= idStart)
            {
                return {};
            }
            return lower.substr(idStart, idEnd - idStart);
        }

        std::unordered_map<std::wstring, DisplayConfigTargetInfo> QueryDisplayTargetsByDeviceName()
        {
            std::unordered_map<std::wstring, DisplayConfigTargetInfo> map;

            std::vector<DISPLAYCONFIG_PATH_INFO> paths;
            std::vector<DISPLAYCONFIG_MODE_INFO> modes;

            LONG status = ERROR_SUCCESS;
            for (int attempt = 0; attempt < 4; ++attempt)
            {
                UINT32 pathCount = 0;
                UINT32 modeCount = 0;
                status = GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount);
                if (status != ERROR_SUCCESS || pathCount == 0)
                {
                    return map;
                }

                paths.resize(pathCount);
                modes.resize(modeCount);
                status = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(), &modeCount, modes.data(), nullptr);
                if (status == ERROR_SUCCESS)
                {
                    paths.resize(pathCount);
                    break;
                }
                if (status != ERROR_INSUFFICIENT_BUFFER)
                {
                    return map;
                }
            }

            if (status != ERROR_SUCCESS)
            {
                return map;
            }

            for (const auto& path : paths)
            {
                DISPLAYCONFIG_SOURCE_DEVICE_NAME sourceName{};
                sourceName.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
                sourceName.header.size = sizeof(sourceName);
                sourceName.header.adapterId = path.sourceInfo.adapterId;
                sourceName.header.id = path.sourceInfo.id;
                if (DisplayConfigGetDeviceInfo(&sourceName.header) != ERROR_SUCCESS)
                {
                    continue;
                }

                DISPLAYCONFIG_TARGET_DEVICE_NAME targetName{};
                targetName.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
                targetName.header.size = sizeof(targetName);
                targetName.header.adapterId = path.targetInfo.adapterId;
                targetName.header.id = path.targetInfo.id;
                if (DisplayConfigGetDeviceInfo(&targetName.header) != ERROR_SUCCESS)
                {
                    continue;
                }

                DisplayConfigTargetInfo info;
                info.friendlyName = targetName.monitorFriendlyDeviceName;
                info.monitorDevicePath = targetName.monitorDevicePath;
                info.isInternal = IsInternalTechnology(targetName.outputTechnology);

                map.emplace(ToLowerCopy(sourceName.viewGdiDeviceName), std::move(info));
            }

            return map;
        }

        int MatchWmiIndex(const std::vector<WmiBrightnessInfo>& wmiList, const std::vector<bool>& used, const std::wstring& monitorDevicePath)
        {
            const std::wstring hwSegment = ExtractHardwareSegment(monitorDevicePath);
            if (!hwSegment.empty())
            {
                for (size_t i = 0; i < wmiList.size(); ++i)
                {
                    if (used[i])
                    {
                        continue;
                    }
                    const std::wstring lowerInstance = ToLowerCopy(wmiList[i].instanceName);
                    if (lowerInstance.find(hwSegment) != std::wstring::npos)
                    {
                        return static_cast<int>(i);
                    }
                }
            }

            for (size_t i = 0; i < wmiList.size(); ++i)
            {
                if (!used[i])
                {
                    return static_cast<int>(i);
                }
            }

            return -1;
        }

        void ApplyDdcFeaturesToState(const DdcPhysicalMonitorInfo& ddc, MonitorState& state)
        {
            state.capabilitiesString = ddc.capabilitiesString;
            state.supportedVcpCodes = ddc.capabilities.codes;
            for (const auto& feat : ddc.features)
            {
                switch (feat.code)
                {
                case kVcpBrightness:
                    state.brightness = feat;
                    break;
                case kVcpContrast:
                    state.contrast = feat;
                    break;
                case kVcpVolume:
                    state.volume = feat;
                    break;
                case kVcpColorPreset:
                    state.colorPreset = feat;
                    break;
                case kVcpInputSource:
                    state.inputSource = feat;
                    break;
                case kVcpPowerMode:
                    state.powerMode = feat;
                    break;
                default:
                    break;
                }
            }
        }

        bool IdsEqual(std::wstring_view lhs, std::wstring_view rhs) noexcept
        {
            if (lhs.size() != rhs.size())
            {
                return false;
            }
            return _wcsnicmp(lhs.data(), rhs.data(), lhs.size()) == 0;
        }
    }

    VcpFeatureState* MonitorManager::FindFeature(MonitorState& state, uint8_t vcpCode) noexcept
    {
        switch (vcpCode)
        {
        case kVcpBrightness:
            return &state.brightness;
        case kVcpContrast:
            return &state.contrast;
        case kVcpVolume:
            return &state.volume;
        case kVcpColorPreset:
            return &state.colorPreset;
        case kVcpInputSource:
            return &state.inputSource;
        case kVcpPowerMode:
            return &state.powerMode;
        default:
            return nullptr;
        }
    }

    const VcpFeatureState* MonitorManager::FindFeature(const MonitorState& state, uint8_t vcpCode) noexcept
    {
        switch (vcpCode)
        {
        case kVcpBrightness:
            return &state.brightness;
        case kVcpContrast:
            return &state.contrast;
        case kVcpVolume:
            return &state.volume;
        case kVcpColorPreset:
            return &state.colorPreset;
        case kVcpInputSource:
            return &state.inputSource;
        case kVcpPowerMode:
            return &state.powerMode;
        default:
            return nullptr;
        }
    }

    MonitorManager::~MonitorManager() noexcept
    {
        // Release cached DDC handles deterministically before DLL unload / process exit.
        DdcController::ReleaseCachedHandles();
    }

    std::vector<MonitorState> MonitorManager::DiscoverMonitors(bool maxCompatibilityMode)
    {
        // Drop handles for HMONITORs that may no longer exist; QueryMonitor re-caches live ones.
        DdcController::ReleaseCachedHandles();

        std::vector<EnumeratedMonitor> enumerated;
        EnumDisplayMonitors(nullptr, nullptr, EnumMonitorProc, reinterpret_cast<LPARAM>(&enumerated));

        std::sort(enumerated.begin(), enumerated.end(), [](const EnumeratedMonitor& a, const EnumeratedMonitor& b) {
            return _wcsicmp(a.deviceName.c_str(), b.deviceName.c_str()) < 0;
        });

        const auto targetMap = QueryDisplayTargetsByDeviceName();
        const auto wmiMonitors = WmiController::QueryBrightness();
        std::vector<bool> wmiUsed(wmiMonitors.size(), false);

        std::vector<MonitorEntry> entries;
        entries.reserve(enumerated.size());
        int nextDisplayIndex = 1;

        for (const auto& mon : enumerated)
        {
            const auto targetIt = targetMap.find(ToLowerCopy(mon.deviceName));
            const DisplayConfigTargetInfo* targetInfo = (targetIt != targetMap.end()) ? &targetIt->second : nullptr;
            const std::wstring baseId = (targetInfo != nullptr && !targetInfo->monitorDevicePath.empty())
                ? targetInfo->monitorDevicePath
                : mon.deviceName;
            const bool isInternal = (targetInfo != nullptr) && targetInfo->isInternal;

            if (isInternal)
            {
                const int wmiIdx = MatchWmiIndex(wmiMonitors, wmiUsed, baseId);
                if (wmiIdx >= 0)
                {
                    wmiUsed[static_cast<size_t>(wmiIdx)] = true;

                    MonitorEntry entry;
                    entry.hMonitor = mon.hMonitor;
                    entry.wmiInstanceName = wmiMonitors[static_cast<size_t>(wmiIdx)].instanceName;
                    entry.state.id = baseId;
                    entry.state.deviceName = mon.deviceName;
                    entry.state.displayIndex = nextDisplayIndex++;
                    entry.state.isPrimary = mon.isPrimary;
                    entry.state.monitorRect = mon.monitorRect;
                    entry.state.workRect = mon.workRect;
                    entry.state.backend = MonitorBackend::Wmi;
                    entry.state.friendlyName = (targetInfo != nullptr && !targetInfo->friendlyName.empty())
                        ? targetInfo->friendlyName
                        : (L"Display " + std::to_wstring(entry.state.displayIndex));
                    entry.state.brightness.code = kVcpBrightness;
                    entry.state.brightness.supported = true;
                    entry.state.brightness.currentValue = wmiMonitors[static_cast<size_t>(wmiIdx)].currentBrightness;
                    entry.state.brightness.maxValue = 100;
                    entry.state.supportedVcpCodes.push_back(kVcpBrightness);
                    entries.push_back(std::move(entry));
                    continue;
                }
            }

            const auto ddcList = DdcController::QueryMonitor(mon.hMonitor, maxCompatibilityMode);
            if (!ddcList.empty())
            {
                for (size_t idx = 0; idx < ddcList.size(); ++idx)
                {
                    const auto& ddc = ddcList[idx];
                    MonitorEntry entry;
                    entry.hMonitor = mon.hMonitor;
                    entry.physicalIndex = idx;
                    entry.state.id = (ddcList.size() == 1) ? baseId : (baseId + L"#" + std::to_wstring(idx));
                    entry.state.deviceName = mon.deviceName;
                    entry.state.displayIndex = nextDisplayIndex++;
                    entry.state.isPrimary = mon.isPrimary;
                    entry.state.monitorRect = mon.monitorRect;
                    entry.state.workRect = mon.workRect;
                    entry.state.backend = ddc.hasAnySupportedVcp ? MonitorBackend::DdcCi : MonitorBackend::Unknown;
                    if (targetInfo != nullptr && !targetInfo->friendlyName.empty())
                    {
                        entry.state.friendlyName = targetInfo->friendlyName;
                    }
                    else if (!ddc.description.empty())
                    {
                        entry.state.friendlyName = ddc.description;
                    }
                    else
                    {
                        entry.state.friendlyName = L"Display " + std::to_wstring(entry.state.displayIndex);
                    }

                    ApplyDdcFeaturesToState(ddc, entry.state);
                    entries.push_back(std::move(entry));
                }
                continue;
            }

            MonitorEntry fallback;
            fallback.hMonitor = mon.hMonitor;
            fallback.state.id = baseId;
            fallback.state.deviceName = mon.deviceName;
            fallback.state.displayIndex = nextDisplayIndex++;
            fallback.state.isPrimary = mon.isPrimary;
            fallback.state.monitorRect = mon.monitorRect;
            fallback.state.workRect = mon.workRect;
            fallback.state.backend = MonitorBackend::Unknown;
            fallback.state.friendlyName = (targetInfo != nullptr && !targetInfo->friendlyName.empty())
                ? targetInfo->friendlyName
                : (L"Display " + std::to_wstring(fallback.state.displayIndex));
            entries.push_back(std::move(fallback));
        }

        std::vector<MonitorState> snapshot;
        snapshot.reserve(entries.size());
        {
            const std::lock_guard<std::mutex> lock(m_mutex);
            m_entries = std::move(entries);
            for (const auto& entry : m_entries)
            {
                snapshot.push_back(entry.state);
            }
        }
        return snapshot;
    }

    bool MonitorManager::SetScaledVcp(const std::wstring& monitorId, uint8_t vcpCode, int percent)
    {
        MonitorBackend backend = MonitorBackend::Unknown;
        HMONITOR hMonitor = nullptr;
        size_t physicalIndex = 0;
        std::wstring wmiInstanceName;
        uint32_t maxValue = 100;
        bool supported = false;

        {
            const std::lock_guard<std::mutex> lock(m_mutex);
            for (const auto& entry : m_entries)
            {
                if (!IdsEqual(entry.state.id, monitorId))
                {
                    continue;
                }
                backend = entry.state.backend;
                hMonitor = entry.hMonitor;
                physicalIndex = entry.physicalIndex;
                wmiInstanceName = entry.wmiInstanceName;
                if (const auto* feat = FindFeature(entry.state, vcpCode))
                {
                    supported = feat->supported;
                    maxValue = (feat->maxValue > 0) ? feat->maxValue : 100U;
                }
                break;
            }
        }

        if (backend == MonitorBackend::Unknown || !supported)
        {
            return false;
        }

        const int clampedPercent = std::clamp(percent, 0, 100);
        if (backend == MonitorBackend::Wmi)
        {
            if (vcpCode != kVcpBrightness)
            {
                return false;
            }
            const auto level = static_cast<uint8_t>(clampedPercent);
            if (!WmiController::SetBrightness(level, wmiInstanceName))
            {
                return false;
            }

            const std::lock_guard<std::mutex> lock(m_mutex);
            for (auto& entry : m_entries)
            {
                if (IdsEqual(entry.state.id, monitorId))
                {
                    entry.state.brightness.currentValue = level;
                    break;
                }
            }
            return true;
        }

        const uint32_t rawValue = ScaleFromPercent(clampedPercent, maxValue);
        if (!DdcController::SetVcpFeatureForMonitor(hMonitor, physicalIndex, vcpCode, rawValue))
        {
            return false;
        }

        const std::lock_guard<std::mutex> lock(m_mutex);
        for (auto& entry : m_entries)
        {
            if (IdsEqual(entry.state.id, monitorId))
            {
                if (auto* feat = FindFeature(entry.state, vcpCode))
                {
                    feat->currentValue = rawValue;
                }
                break;
            }
        }
        return true;
    }

    bool MonitorManager::SetBrightness(const std::wstring& monitorId, int percent)
    {
        return SetScaledVcp(monitorId, kVcpBrightness, percent);
    }

    bool MonitorManager::SetContrast(const std::wstring& monitorId, int percent)
    {
        return SetScaledVcp(monitorId, kVcpContrast, percent);
    }

    bool MonitorManager::SetVolume(const std::wstring& monitorId, int percent)
    {
        return SetScaledVcp(monitorId, kVcpVolume, percent);
    }

    bool MonitorManager::SetVcpRaw(const std::wstring& monitorId, uint8_t vcpCode, uint32_t rawValue)
    {
        MonitorBackend backend = MonitorBackend::Unknown;
        HMONITOR hMonitor = nullptr;
        size_t physicalIndex = 0;

        {
            const std::lock_guard<std::mutex> lock(m_mutex);
            for (const auto& entry : m_entries)
            {
                if (IdsEqual(entry.state.id, monitorId))
                {
                    backend = entry.state.backend;
                    hMonitor = entry.hMonitor;
                    physicalIndex = entry.physicalIndex;
                    break;
                }
            }
        }

        if (backend != MonitorBackend::DdcCi)
        {
            return false;
        }

        if (!DdcController::SetVcpFeatureForMonitor(hMonitor, physicalIndex, vcpCode, rawValue))
        {
            return false;
        }

        const std::lock_guard<std::mutex> lock(m_mutex);
        for (auto& entry : m_entries)
        {
            if (IdsEqual(entry.state.id, monitorId))
            {
                if (auto* feat = FindFeature(entry.state, vcpCode))
                {
                    feat->currentValue = rawValue;
                }
                break;
            }
        }
        return true;
    }

    void MonitorManager::ApplyProfile(const PowerDisplayProfile& profile)
    {
        for (const auto& setting : profile.monitorSettings)
        {
            if (setting.brightness.has_value())
            {
                SetBrightness(setting.monitorId, *setting.brightness);
            }
            if (setting.contrast.has_value())
            {
                SetContrast(setting.monitorId, *setting.contrast);
            }
            if (setting.volume.has_value())
            {
                SetVolume(setting.monitorId, *setting.volume);
            }
            if (setting.colorTemperatureVcp.has_value() && *setting.colorTemperatureVcp >= 0)
            {
                SetVcpRaw(setting.monitorId, kVcpColorPreset, static_cast<uint32_t>(*setting.colorTemperatureVcp));
            }
        }
    }

    std::vector<MonitorState> MonitorManager::GetCachedMonitors() const
    {
        std::vector<MonitorState> snapshot;
        const std::lock_guard<std::mutex> lock(m_mutex);
        snapshot.reserve(m_entries.size());
        for (const auto& entry : m_entries)
        {
            snapshot.push_back(entry.state);
        }
        return snapshot;
    }
}
