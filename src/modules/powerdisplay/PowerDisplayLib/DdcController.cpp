// Copyright (c) Microsoft Corporation
// The Microsoft Corporation licenses this file to you under the MIT license.
// See the LICENSE file in the project root for more information.

#include "DdcController.h"
#include "VcpCodes.h"

#include <lowlevelmonitorconfigurationapi.h>
#include <physicalmonitorenumerationapi.h>

#include <common/logger/logger.h>

#include <array>
#include <cstring>
#include <cwchar>

namespace PowerDisplayCore
{
    namespace
    {
        constexpr DWORD kMaxCapabilitiesLength = 65536;
        constexpr int kMaxDdcAttempts = 3; // initial try + 2 retries
        constexpr DWORD kRetryDelayMs = 20;

        constexpr std::array<uint8_t, 5> kCompatProbeCodes = {
            kVcpBrightness,
            kVcpContrast,
            kVcpColorPreset,
            kVcpInputSource,
            kVcpVolume
        };

        constexpr std::array<uint8_t, 6> kTrackedCoreCodes = {
            kVcpBrightness,
            kVcpContrast,
            kVcpVolume,
            kVcpColorPreset,
            kVcpInputSource,
            kVcpPowerMode
        };

        class ScopedPhysicalMonitors
        {
        public:
            ScopedPhysicalMonitors() noexcept = default;

            ~ScopedPhysicalMonitors() noexcept
            {
                if (!m_monitors.empty())
                {
                    DestroyPhysicalMonitors(static_cast<DWORD>(m_monitors.size()), m_monitors.data());
                }
            }

            ScopedPhysicalMonitors(const ScopedPhysicalMonitors&) = delete;
            ScopedPhysicalMonitors& operator=(const ScopedPhysicalMonitors&) = delete;

            bool Enumerate(HMONITOR hMonitor)
            {
                if (hMonitor == nullptr)
                {
                    return false;
                }

                DWORD count = 0;
                if (!GetNumberOfPhysicalMonitorsFromHMONITOR(hMonitor, &count) || count == 0)
                {
                    return false;
                }

                m_monitors.resize(count);
                if (!GetPhysicalMonitorsFromHMONITOR(hMonitor, count, m_monitors.data()))
                {
                    m_monitors.clear();
                    return false;
                }

                return true;
            }

            const std::vector<PHYSICAL_MONITOR>& Get() const noexcept
            {
                return m_monitors;
            }

        private:
            std::vector<PHYSICAL_MONITOR> m_monitors;
        };

        std::string ReadCapabilitiesString(HANDLE physicalMonitor)
        {
            DWORD length = 0;
            if (!GetCapabilitiesStringLength(physicalMonitor, &length) || length == 0 || length > kMaxCapabilitiesLength)
            {
                return {};
            }

            std::string buffer(length, '\0');
            if (!CapabilitiesRequestAndCapabilitiesReply(physicalMonitor, buffer.data(), length))
            {
                return {};
            }

            const size_t nulPos = buffer.find('\0');
            if (nulPos != std::string::npos)
            {
                buffer.resize(nulPos);
            }
            return buffer;
        }

        std::wstring AsciiToWide(std::string_view ascii)
        {
            std::wstring result;
            result.reserve(ascii.size());
            for (const char ch : ascii)
            {
                const auto uch = static_cast<unsigned char>(ch);
                result.push_back(uch <= 0x7FU ? static_cast<wchar_t>(uch) : L'?');
            }
            return result;
        }
    }

    bool DdcController::GetVcpFeature(HANDLE physicalMonitor, uint8_t vcpCode, uint32_t& currentValue, uint32_t& maxValue) noexcept
    {
        if (physicalMonitor == nullptr)
        {
            return false;
        }

        for (int attempt = 0; attempt < kMaxDdcAttempts; ++attempt)
        {
            if (attempt > 0)
            {
                Sleep(kRetryDelayMs);
            }

            MC_VCP_CODE_TYPE codeType = MC_MOMENTARY;
            DWORD current = 0;
            DWORD maximum = 0;
            if (GetVCPFeatureAndVCPFeatureReply(physicalMonitor, static_cast<BYTE>(vcpCode), &codeType, &current, &maximum))
            {
                currentValue = static_cast<uint32_t>(current);
                maxValue = static_cast<uint32_t>(maximum);
                return true;
            }
        }

        return false;
    }

    bool DdcController::SetVcpFeature(HANDLE physicalMonitor, uint8_t vcpCode, uint32_t value) noexcept
    {
        if (physicalMonitor == nullptr)
        {
            return false;
        }

        for (int attempt = 0; attempt < kMaxDdcAttempts; ++attempt)
        {
            if (attempt > 0)
            {
                Sleep(kRetryDelayMs);
            }

            if (SetVCPFeature(physicalMonitor, static_cast<BYTE>(vcpCode), static_cast<DWORD>(value)))
            {
                return true;
            }
        }

        return false;
    }

    std::vector<DdcPhysicalMonitorInfo> DdcController::QueryMonitor(HMONITOR hMonitor, bool maxCompatibilityMode)
    {
        std::vector<DdcPhysicalMonitorInfo> results;
        ScopedPhysicalMonitors physicalMonitors;
        if (!physicalMonitors.Enumerate(hMonitor))
        {
            return results;
        }

        results.reserve(physicalMonitors.Get().size());
        for (const auto& pm : physicalMonitors.Get())
        {
            DdcPhysicalMonitorInfo info;
            const size_t descLen = wcsnlen_s(pm.szPhysicalMonitorDescription, PHYSICAL_MONITOR_DESCRIPTION_SIZE);
            info.description.assign(pm.szPhysicalMonitorDescription, descLen);

            const std::string rawCaps = ReadCapabilitiesString(pm.hPhysicalMonitor);
            info.capabilitiesString = AsciiToWide(rawCaps);
            info.capabilities = ParseMccsCapabilities(rawCaps);

            if (maxCompatibilityMode && info.capabilities.codes.empty())
            {
                for (const uint8_t code : kCompatProbeCodes)
                {
                    uint32_t current = 0;
                    uint32_t maximum = 0;
                    if (GetVcpFeature(pm.hPhysicalMonitor, code, current, maximum))
                    {
                        info.capabilities.codes.push_back(code);
                        VcpFeatureState state;
                        state.code = code;
                        state.supported = true;
                        state.currentValue = current;
                        state.maxValue = (maximum > 0) ? maximum : 100U;
                        info.features.push_back(std::move(state));
                        info.hasAnySupportedVcp = true;
                    }
                }
                results.push_back(std::move(info));
                continue;
            }

            for (const uint8_t code : kTrackedCoreCodes)
            {
                if (!info.capabilities.Supports(code))
                {
                    continue;
                }

                VcpFeatureState state;
                state.code = code;
                if (const auto it = info.capabilities.discreteValues.find(code); it != info.capabilities.discreteValues.end())
                {
                    state.discreteValues = it->second;
                }

                uint32_t current = 0;
                uint32_t maximum = 0;
                if (GetVcpFeature(pm.hPhysicalMonitor, code, current, maximum))
                {
                    state.supported = true;
                    state.currentValue = current;
                    state.maxValue = (maximum > 0) ? maximum : 100U;
                    info.hasAnySupportedVcp = true;
                }
                else
                {
                    Logger::debug(L"PowerDisplay DDC: failed to read VCP 0x{:02X} on '{}'", code, info.description);
                }

                info.features.push_back(std::move(state));
            }

            results.push_back(std::move(info));
        }

        return results;
    }

    bool DdcController::GetVcpFeatureForMonitor(HMONITOR hMonitor, size_t physicalMonitorIndex, uint8_t vcpCode, uint32_t& currentValue, uint32_t& maxValue) noexcept
    {
        try
        {
            ScopedPhysicalMonitors physicalMonitors;
            if (!physicalMonitors.Enumerate(hMonitor) || physicalMonitorIndex >= physicalMonitors.Get().size())
            {
                return false;
            }
            return GetVcpFeature(physicalMonitors.Get()[physicalMonitorIndex].hPhysicalMonitor, vcpCode, currentValue, maxValue);
        }
        catch (...)
        {
            return false;
        }
    }

    bool DdcController::SetVcpFeatureForMonitor(HMONITOR hMonitor, size_t physicalMonitorIndex, uint8_t vcpCode, uint32_t value) noexcept
    {
        try
        {
            ScopedPhysicalMonitors physicalMonitors;
            if (!physicalMonitors.Enumerate(hMonitor) || physicalMonitorIndex >= physicalMonitors.Get().size())
            {
                return false;
            }
            return SetVcpFeature(physicalMonitors.Get()[physicalMonitorIndex].hPhysicalMonitor, vcpCode, value);
        }
        catch (...)
        {
            return false;
        }
    }
}
