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
#include <mutex>
#include <unordered_map>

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

        constexpr int kMaxPhysicalMonitorAttempts = 3;
        constexpr DWORD kPhysicalMonitorRetryDelayMs = 200;
        constexpr int kMaxCapabilitiesAttempts = 3;
        constexpr DWORD kCapabilitiesRetryDelayMs = 100;

        void DestroyHandles(std::vector<PHYSICAL_MONITOR>& monitors) noexcept
        {
            for (auto& pm : monitors)
            {
                if (pm.hPhysicalMonitor != nullptr)
                {
                    DestroyPhysicalMonitor(pm.hPhysicalMonitor);
                    pm.hPhysicalMonitor = nullptr;
                }
            }
            monitors.clear();
        }

        // Some monitors (observed on DisplayPort) report success from GetPhysicalMonitorsFromHMONITOR
        // but return NULL in hPhysicalMonitor on the first call. Retry, mirroring upstream PowerToys.
        bool EnumeratePhysicalMonitors(HMONITOR hMonitor, std::vector<PHYSICAL_MONITOR>& out) noexcept
        {
            out.clear();
            if (hMonitor == nullptr)
            {
                return false;
            }

            try
            {
                for (int attempt = 0; attempt < kMaxPhysicalMonitorAttempts; ++attempt)
                {
                    if (attempt > 0)
                    {
                        Sleep(kPhysicalMonitorRetryDelayMs);
                    }

                    DWORD count = 0;
                    if (!GetNumberOfPhysicalMonitorsFromHMONITOR(hMonitor, &count) || count == 0)
                    {
                        Logger::debug(L"PowerDisplay DDC: GetNumberOfPhysicalMonitorsFromHMONITOR failed on attempt {}", attempt + 1);
                        continue;
                    }

                    std::vector<PHYSICAL_MONITOR> monitors(count);
                    if (!GetPhysicalMonitorsFromHMONITOR(hMonitor, count, monitors.data()))
                    {
                        Logger::debug(L"PowerDisplay DDC: GetPhysicalMonitorsFromHMONITOR failed on attempt {}", attempt + 1);
                        continue;
                    }

                    bool anyNull = false;
                    for (size_t i = 0; i < monitors.size(); ++i)
                    {
                        if (monitors[i].hPhysicalMonitor == nullptr)
                        {
                            Logger::debug(L"PowerDisplay DDC: physical monitor [{}] has NULL handle on attempt {}", i, attempt + 1);
                            anyNull = true;
                        }
                    }

                    if (anyNull)
                    {
                        if (attempt < kMaxPhysicalMonitorAttempts - 1)
                        {
                            DestroyHandles(monitors);
                            continue;
                        }

                        std::erase_if(monitors, [](const PHYSICAL_MONITOR& pm) noexcept {
                            return pm.hPhysicalMonitor == nullptr;
                        });
                        if (!monitors.empty())
                        {
                            Logger::warn(L"PowerDisplay DDC: NULL handles still present after {} attempts; using {} valid handle(s)", kMaxPhysicalMonitorAttempts, monitors.size());
                            out = std::move(monitors);
                            return true;
                        }
                        continue;
                    }

                    out = std::move(monitors);
                    return true;
                }
            }
            catch (...)
            {
                DestroyHandles(out);
            }

            Logger::warn(L"PowerDisplay DDC: failed to obtain valid physical monitor handles after {} attempts", kMaxPhysicalMonitorAttempts);
            return false;
        }

        // Physical monitor handles are cached per HMONITOR across discovery so slider
        // changes do not re-open handles. Refreshed on each QueryMonitor (rediscovery)
        // and destroyed on MonitorManager destruction / process shutdown.
        // Callers must hold Mutex() before calling *Locked methods.
        class PhysicalMonitorCache
        {
        public:
            ~PhysicalMonitorCache() noexcept
            {
                std::lock_guard lock(m_ioMutex);
                ClearLocked();
            }

            // Re-enumerates and replaces the cached entry. Returns a copy of the handles.
            std::vector<PHYSICAL_MONITOR> RefreshLocked(HMONITOR hMonitor)
            {
                InvalidateLocked(hMonitor);

                std::vector<PHYSICAL_MONITOR> monitors;
                if (!EnumeratePhysicalMonitors(hMonitor, monitors))
                {
                    return {};
                }
                m_cache.emplace(hMonitor, monitors);
                return monitors;
            }

            HANDLE GetHandleLocked(HMONITOR hMonitor, size_t index)
            {
                auto it = m_cache.find(hMonitor);
                if (it == m_cache.end())
                {
                    std::vector<PHYSICAL_MONITOR> monitors;
                    if (!EnumeratePhysicalMonitors(hMonitor, monitors))
                    {
                        return nullptr;
                    }
                    it = m_cache.emplace(hMonitor, std::move(monitors)).first;
                }
                return index < it->second.size() ? it->second[index].hPhysicalMonitor : nullptr;
            }

            void InvalidateLocked(HMONITOR hMonitor)
            {
                if (auto it = m_cache.find(hMonitor); it != m_cache.end())
                {
                    DestroyHandles(it->second);
                    m_cache.erase(it);
                }
            }

            void ClearLocked()
            {
                for (auto& [_, monitors] : m_cache)
                {
                    DestroyHandles(monitors);
                }
                m_cache.clear();
            }

            // Serializes DDC I/O and cache mutations on cached handles.
            std::mutex& Mutex() noexcept { return m_ioMutex; }

        private:
            std::mutex m_ioMutex;
            std::unordered_map<HMONITOR, std::vector<PHYSICAL_MONITOR>> m_cache;
        };

        PhysicalMonitorCache& Cache()
        {
            static PhysicalMonitorCache cache;
            return cache;
        }

        std::string ReadCapabilitiesStringOnce(HANDLE physicalMonitor)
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

        std::string ReadCapabilitiesString(HANDLE physicalMonitor)
        {
            if (physicalMonitor == nullptr)
            {
                return {};
            }

            for (int attempt = 0; attempt < kMaxCapabilitiesAttempts; ++attempt)
            {
                if (attempt > 0)
                {
                    Sleep(kCapabilitiesRetryDelayMs);
                }

                std::string caps = ReadCapabilitiesStringOnce(physicalMonitor);
                if (!caps.empty())
                {
                    return caps;
                }
                Logger::debug(L"PowerDisplay DDC: capabilities read failed on attempt {}", attempt + 1);
            }
            return {};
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
        std::lock_guard ioLock(Cache().Mutex());
        const std::vector<PHYSICAL_MONITOR> physicalMonitors = Cache().RefreshLocked(hMonitor);
        if (physicalMonitors.empty())
        {
            return results;
        }

        results.reserve(physicalMonitors.size());
        for (const auto& pm : physicalMonitors)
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

    void DdcController::ReleaseCachedHandles() noexcept
    {
        try
        {
            std::lock_guard ioLock(Cache().Mutex());
            Cache().ClearLocked();
        }
        catch (...)
        {
        }
    }

    bool DdcController::GetVcpFeatureForMonitor(HMONITOR hMonitor, size_t physicalMonitorIndex, uint8_t vcpCode, uint32_t& currentValue, uint32_t& maxValue) noexcept
    {
        try
        {
            std::lock_guard ioLock(Cache().Mutex());
            HANDLE handle = Cache().GetHandleLocked(hMonitor, physicalMonitorIndex);
            if (handle == nullptr)
            {
                return false;
            }
            if (GetVcpFeature(handle, vcpCode, currentValue, maxValue))
            {
                return true;
            }

            // Cached handle may be stale (monitor replugged / mode change): reopen once.
            Cache().InvalidateLocked(hMonitor);
            handle = Cache().GetHandleLocked(hMonitor, physicalMonitorIndex);
            return handle != nullptr && GetVcpFeature(handle, vcpCode, currentValue, maxValue);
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
            std::lock_guard ioLock(Cache().Mutex());
            HANDLE handle = Cache().GetHandleLocked(hMonitor, physicalMonitorIndex);
            if (handle == nullptr)
            {
                return false;
            }
            if (SetVcpFeature(handle, vcpCode, value))
            {
                return true;
            }

            // Cached handle may be stale (monitor replugged / mode change): reopen once.
            Cache().InvalidateLocked(hMonitor);
            handle = Cache().GetHandleLocked(hMonitor, physicalMonitorIndex);
            return handle != nullptr && SetVcpFeature(handle, vcpCode, value);
        }
        catch (...)
        {
            return false;
        }
    }
}
