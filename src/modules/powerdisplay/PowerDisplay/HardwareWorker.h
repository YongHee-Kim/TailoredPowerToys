// Copyright (c) Microsoft Corporation
// The Microsoft Corporation licenses this file to you under the MIT license.
// See the LICENSE file in the project root for more information.

#pragma once

#include <DisplayModels.h>
#include <MonitorManager.h>
#include <PowerDisplaySettings.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

namespace PowerDisplayApp
{
    inline constexpr UINT WM_APP_HARDWARE_UPDATED = WM_APP + 201;

    struct HardwareSnapshot
    {
        std::vector<PowerDisplayCore::MonitorState> monitors;
        bool discovering = false;
        bool initialDiscoveryDone = false;
        uint64_t snapshotSeq = 0;
        uint64_t authoritativeSyncSeq = 0;
        std::unordered_map<std::wstring, uint64_t> completedSeqs;
    };

    class HardwareWorker
    {
    public:
        HardwareWorker() = default;
        ~HardwareWorker();

        HardwareWorker(const HardwareWorker&) = delete;
        HardwareWorker& operator=(const HardwareWorker&) = delete;

        void Start(HWND notifyHwnd);
        void Stop();

        void RequestDiscover(bool maxCompatibilityMode, bool initialStartup, bool restoreOnStartup);
        void RequestSetVcpPercent(const std::wstring& monitorId, uint8_t vcpCode, int percent, uint64_t userSeq);
        void RequestSetVcpRaw(const std::wstring& monitorId, uint8_t vcpCode, uint32_t rawValue, uint64_t userSeq);
        void RequestApplyProfile(PowerDisplayCore::PowerDisplayProfile profile);

        HardwareSnapshot GetSnapshot() const;

        static std::wstring MakeControlKey(std::wstring_view monitorId, uint8_t vcpCode);
        static std::filesystem::path GetLastStatePath();

    private:
        struct DiscoverRequest
        {
            bool maxCompatibilityMode = false;
            bool initialStartup = false;
            bool restoreOnStartup = false;
        };

        struct PendingWrite
        {
            std::wstring key;
            std::wstring monitorId;
            uint8_t vcpCode = 0;
            bool isPercent = true;
            uint32_t value = 0;
            uint64_t userSeq = 0;
        };

        void ThreadMain();
        void PublishSnapshot(bool authoritative);
        void ApplyLastStateGently(const std::vector<PowerDisplayCore::MonitorState>& monitors);
        void PersistLastStateLockedFree(const std::vector<PowerDisplayCore::MonitorState>& monitors);
        void NotifyUi(WPARAM wParam) const noexcept;

        static bool IdsEqual(std::wstring_view lhs, std::wstring_view rhs) noexcept;
        static const PowerDisplayCore::VcpFeatureState* FindFeature(const PowerDisplayCore::MonitorState& state, uint8_t vcpCode) noexcept;

        HWND m_notifyHwnd = nullptr;
        std::thread m_thread;
        mutable std::mutex m_queueMutex;
        std::condition_variable m_cv;

        bool m_stopRequested = false;
        std::optional<DiscoverRequest> m_pendingDiscover;
        std::deque<PendingWrite> m_pendingWrites;
        std::deque<PowerDisplayCore::PowerDisplayProfile> m_pendingProfiles;

        bool m_lastStateDirty = false;
        std::chrono::steady_clock::time_point m_lastStateDirtyAt{};

        mutable std::mutex m_snapshotMutex;
        HardwareSnapshot m_snapshot;

        PowerDisplayCore::MonitorManager m_manager;
    };
}
