// Copyright (c) Microsoft Corporation
// The Microsoft Corporation licenses this file to you under the MIT license.
// See the LICENSE file in the project root for more information.

#include "pch.h"
#include "HardwareWorker.h"

#include <VcpCodes.h>
#include <common/logger/logger.h>

namespace PowerDisplayApp
{
    namespace
    {
        constexpr auto kLastStateDebounce = std::chrono::milliseconds(1500);
        constexpr auto kGentleRestoreStepDelay = std::chrono::milliseconds(25);
        constexpr wchar_t kLastStateProfileName[] = L"__last_state__";

        class ScopedComMta
        {
        public:
            ScopedComMta() noexcept
            {
                const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                m_uninit = (hr == S_OK || hr == S_FALSE);
            }

            ~ScopedComMta() noexcept
            {
                if (m_uninit)
                {
                    CoUninitialize();
                }
            }

            ScopedComMta(const ScopedComMta&) = delete;
            ScopedComMta& operator=(const ScopedComMta&) = delete;

        private:
            bool m_uninit = false;
        };

        std::wstring ToLowerCopy(std::wstring_view text)
        {
            std::wstring out;
            out.reserve(text.size());
            for (const wchar_t ch : text)
            {
                out.push_back(static_cast<wchar_t>(std::towlower(ch)));
            }
            return out;
        }
    }

    HardwareWorker::~HardwareWorker()
    {
        Stop();
    }

    void HardwareWorker::Start(HWND notifyHwnd)
    {
        Stop();

        m_notifyHwnd = notifyHwnd;
        {
            const std::lock_guard<std::mutex> lock(m_queueMutex);
            m_stopRequested = false;
            m_pendingDiscover.reset();
            m_pendingWrites.clear();
            m_pendingProfiles.clear();
            m_lastStateDirty = false;
        }

        m_thread = std::thread([this]() { ThreadMain(); });
    }

    void HardwareWorker::Stop()
    {
        if (!m_thread.joinable())
        {
            return;
        }

        {
            const std::lock_guard<std::mutex> lock(m_queueMutex);
            m_stopRequested = true;
            m_pendingDiscover.reset();
            m_pendingWrites.clear();
            m_pendingProfiles.clear();
        }
        m_cv.notify_all();
        m_thread.join();
    }

    void HardwareWorker::RequestDiscover(bool maxCompatibilityMode, bool initialStartup, bool restoreOnStartup)
    {
        {
            const std::lock_guard<std::mutex> lock(m_queueMutex);
            m_pendingDiscover = DiscoverRequest{
                .maxCompatibilityMode = maxCompatibilityMode,
                .initialStartup = initialStartup,
                .restoreOnStartup = restoreOnStartup
            };
        }
        m_cv.notify_one();
    }

    void HardwareWorker::RequestSetVcpPercent(const std::wstring& monitorId, uint8_t vcpCode, int percent, uint64_t userSeq)
    {
        if (monitorId.empty())
        {
            return;
        }

        const uint32_t clamped = static_cast<uint32_t>(std::clamp(percent, 0, 100));
        const std::wstring key = MakeControlKey(monitorId, vcpCode);

        {
            const std::lock_guard<std::mutex> lock(m_queueMutex);
            for (auto& existing : m_pendingWrites)
            {
                if (existing.key == key)
                {
                    existing.isPercent = true;
                    existing.value = clamped;
                    existing.userSeq = userSeq;
                    m_cv.notify_one();
                    return;
                }
            }

            m_pendingWrites.push_back(PendingWrite{
                .key = key,
                .monitorId = monitorId,
                .vcpCode = vcpCode,
                .isPercent = true,
                .value = clamped,
                .userSeq = userSeq
            });
        }
        m_cv.notify_one();
    }

    void HardwareWorker::RequestSetVcpRaw(const std::wstring& monitorId, uint8_t vcpCode, uint32_t rawValue, uint64_t userSeq)
    {
        if (monitorId.empty())
        {
            return;
        }

        const std::wstring key = MakeControlKey(monitorId, vcpCode);

        {
            const std::lock_guard<std::mutex> lock(m_queueMutex);
            for (auto& existing : m_pendingWrites)
            {
                if (existing.key == key)
                {
                    existing.isPercent = false;
                    existing.value = rawValue;
                    existing.userSeq = userSeq;
                    m_cv.notify_one();
                    return;
                }
            }

            m_pendingWrites.push_back(PendingWrite{
                .key = key,
                .monitorId = monitorId,
                .vcpCode = vcpCode,
                .isPercent = false,
                .value = rawValue,
                .userSeq = userSeq
            });
        }
        m_cv.notify_one();
    }

    void HardwareWorker::RequestApplyProfile(PowerDisplayCore::PowerDisplayProfile profile)
    {
        if (!profile.IsValid())
        {
            return;
        }

        {
            const std::lock_guard<std::mutex> lock(m_queueMutex);
            // Drop stale queued per-control writes targeting monitors touched by this profile.
            for (auto it = m_pendingWrites.begin(); it != m_pendingWrites.end();)
            {
                bool shadowed = false;
                for (const auto& entry : profile.monitorSettings)
                {
                    if (IdsEqual(entry.monitorId, it->monitorId))
                    {
                        shadowed = true;
                        break;
                    }
                }
                if (shadowed)
                {
                    it = m_pendingWrites.erase(it);
                }
                else
                {
                    ++it;
                }
            }
            m_pendingProfiles.push_back(std::move(profile));
        }
        m_cv.notify_one();
    }

    HardwareSnapshot HardwareWorker::GetSnapshot() const
    {
        const std::lock_guard<std::mutex> lock(m_snapshotMutex);
        return m_snapshot;
    }

    std::wstring HardwareWorker::MakeControlKey(std::wstring_view monitorId, uint8_t vcpCode)
    {
        return std::format(L"{}|{:02X}", ToLowerCopy(monitorId), vcpCode);
    }

    std::filesystem::path HardwareWorker::GetLastStatePath()
    {
        const auto settingsPath = PowerDisplayCore::GetPowerDisplaySettingsPath();
        if (settingsPath.empty())
        {
            return {};
        }
        return settingsPath.parent_path() / L"last_state.json";
    }

    bool HardwareWorker::IdsEqual(std::wstring_view lhs, std::wstring_view rhs) noexcept
    {
        if (lhs.size() != rhs.size())
        {
            return false;
        }
        return _wcsnicmp(lhs.data(), rhs.data(), lhs.size()) == 0;
    }

    const PowerDisplayCore::VcpFeatureState* HardwareWorker::FindFeature(const PowerDisplayCore::MonitorState& state, uint8_t vcpCode) noexcept
    {
        switch (vcpCode)
        {
        case PowerDisplayCore::kVcpBrightness:
            return &state.brightness;
        case PowerDisplayCore::kVcpContrast:
            return &state.contrast;
        case PowerDisplayCore::kVcpVolume:
            return &state.volume;
        case PowerDisplayCore::kVcpColorPreset:
            return &state.colorPreset;
        case PowerDisplayCore::kVcpInputSource:
            return &state.inputSource;
        case PowerDisplayCore::kVcpPowerMode:
            return &state.powerMode;
        default:
            return nullptr;
        }
    }

    void HardwareWorker::NotifyUi(WPARAM wParam) const noexcept
    {
        if (m_notifyHwnd != nullptr && IsWindow(m_notifyHwnd))
        {
            PostMessageW(m_notifyHwnd, WM_APP_HARDWARE_UPDATED, wParam, 0);
        }
    }

    void HardwareWorker::PublishSnapshot(bool authoritative)
    {
        auto monitors = m_manager.GetCachedMonitors();
        {
            const std::lock_guard<std::mutex> lock(m_snapshotMutex);
            m_snapshot.monitors = std::move(monitors);
            ++m_snapshot.snapshotSeq;
            if (authoritative)
            {
                ++m_snapshot.authoritativeSyncSeq;
            }
        }
        NotifyUi(authoritative ? 1U : 0U);
    }

    void HardwareWorker::ApplyLastStateGently(const std::vector<PowerDisplayCore::MonitorState>& monitors)
    {
        const auto lastStatePath = GetLastStatePath();
        if (lastStatePath.empty())
        {
            return;
        }

        std::error_code ec;
        if (!std::filesystem::exists(lastStatePath, ec))
        {
            return;
        }

        const auto profiles = PowerDisplayCore::LoadPowerDisplayProfiles(lastStatePath);
        if (profiles.empty())
        {
            return;
        }

        const auto& saved = profiles.front();
        Logger::info(L"PowerDisplay: gently restoring last-known state ({} monitor entries)", saved.monitorSettings.size());

        bool first = true;
        for (const auto& entry : saved.monitorSettings)
        {
            {
                const std::lock_guard<std::mutex> lock(m_queueMutex);
                if (m_stopRequested)
                {
                    return;
                }
            }

            const PowerDisplayCore::MonitorState* target = nullptr;
            for (const auto& mon : monitors)
            {
                if (IdsEqual(mon.id, entry.monitorId))
                {
                    target = &mon;
                    break;
                }
            }
            if (target == nullptr || target->backend == PowerDisplayCore::MonitorBackend::Unknown)
            {
                continue;
            }

            if (!first)
            {
                std::unique_lock<std::mutex> lock(m_queueMutex);
                m_cv.wait_for(lock, kGentleRestoreStepDelay, [this]() { return m_stopRequested; });
                if (m_stopRequested)
                {
                    return;
                }
            }
            first = false;

            if (entry.brightness.has_value() && target->brightness.supported)
            {
                m_manager.SetBrightness(target->id, std::clamp(*entry.brightness, 0, 100));
            }
            if (entry.contrast.has_value() && target->contrast.supported)
            {
                m_manager.SetContrast(target->id, std::clamp(*entry.contrast, 0, 100));
            }
            if (entry.volume.has_value() && target->volume.supported)
            {
                m_manager.SetVolume(target->id, std::clamp(*entry.volume, 0, 100));
            }
            if (entry.colorTemperatureVcp.has_value() && *entry.colorTemperatureVcp >= 0 && target->colorPreset.supported)
            {
                m_manager.SetVcpRaw(target->id, PowerDisplayCore::kVcpColorPreset, static_cast<uint32_t>(*entry.colorTemperatureVcp));
            }
        }
    }

    void HardwareWorker::PersistLastStateLockedFree(const std::vector<PowerDisplayCore::MonitorState>& monitors)
    {
        const auto lastStatePath = GetLastStatePath();
        if (lastStatePath.empty())
        {
            return;
        }

        PowerDisplayCore::PowerDisplayProfile state;
        state.name = kLastStateProfileName;
        state.id = 0;

        for (const auto& mon : monitors)
        {
            if (mon.backend == PowerDisplayCore::MonitorBackend::Unknown)
            {
                continue;
            }

            PowerDisplayCore::ProfileMonitorSetting entry;
            entry.monitorId = mon.id;
            if (mon.brightness.supported)
            {
                entry.brightness = PowerDisplayCore::NormalizeToPercent(mon.brightness.currentValue, mon.brightness.maxValue);
            }
            if (mon.contrast.supported)
            {
                entry.contrast = PowerDisplayCore::NormalizeToPercent(mon.contrast.currentValue, mon.contrast.maxValue);
            }
            if (mon.volume.supported)
            {
                entry.volume = PowerDisplayCore::NormalizeToPercent(mon.volume.currentValue, mon.volume.maxValue);
            }
            if (mon.colorPreset.supported)
            {
                entry.colorTemperatureVcp = static_cast<int>(mon.colorPreset.currentValue);
            }
            if (entry.brightness || entry.contrast || entry.volume || entry.colorTemperatureVcp)
            {
                state.monitorSettings.push_back(std::move(entry));
            }
        }

        if (state.monitorSettings.empty())
        {
            return;
        }

        const std::vector<PowerDisplayCore::PowerDisplayProfile> wrapper{ std::move(state) };
        const std::string json = PowerDisplayCore::SerializeProfilesJson(wrapper);
        PowerDisplayCore::WriteFileAtomically(lastStatePath, json);
    }

    void HardwareWorker::ThreadMain()
    {
        ScopedComMta comInit;
        Logger::info("PowerDisplay hardware worker thread started");

        for (;;)
        {
            std::optional<DiscoverRequest> discover;
            std::optional<PowerDisplayCore::PowerDisplayProfile> profile;
            std::optional<PendingWrite> write;
            bool flushLastState = false;

            {
                std::unique_lock<std::mutex> lock(m_queueMutex);
                while (!m_stopRequested && !m_pendingDiscover.has_value() && m_pendingProfiles.empty() && m_pendingWrites.empty())
                {
                    if (m_lastStateDirty)
                    {
                        const auto now = std::chrono::steady_clock::now();
                        if (now - m_lastStateDirtyAt >= kLastStateDebounce)
                        {
                            m_lastStateDirty = false;
                            flushLastState = true;
                            break;
                        }
                        const auto remaining = kLastStateDebounce - (now - m_lastStateDirtyAt);
                        m_cv.wait_for(lock, remaining);
                    }
                    else
                    {
                        m_cv.wait(lock);
                    }
                }

                if (m_stopRequested)
                {
                    flushLastState = m_lastStateDirty;
                    m_lastStateDirty = false;
                    if (flushLastState)
                    {
                        lock.unlock();
                        PersistLastStateLockedFree(m_manager.GetCachedMonitors());
                    }
                    break;
                }

                if (flushLastState)
                {
                    lock.unlock();
                    PersistLastStateLockedFree(m_manager.GetCachedMonitors());
                    continue;
                }

                if (m_pendingDiscover.has_value())
                {
                    discover = std::move(m_pendingDiscover);
                    m_pendingDiscover.reset();
                }
                else if (!m_pendingProfiles.empty())
                {
                    profile = std::move(m_pendingProfiles.front());
                    m_pendingProfiles.pop_front();
                }
                else if (!m_pendingWrites.empty())
                {
                    write = std::move(m_pendingWrites.front());
                    m_pendingWrites.pop_front();
                }
            }

            if (discover.has_value())
            {
                {
                    const std::lock_guard<std::mutex> lock(m_snapshotMutex);
                    m_snapshot.discovering = true;
                }
                NotifyUi(0U);

                auto discovered = m_manager.DiscoverMonitors(discover->maxCompatibilityMode);
                if (discover->initialStartup && discover->restoreOnStartup)
                {
                    ApplyLastStateGently(discovered);
                    discovered = m_manager.GetCachedMonitors();
                }

                {
                    const std::lock_guard<std::mutex> lock(m_snapshotMutex);
                    m_snapshot.monitors = std::move(discovered);
                    m_snapshot.discovering = false;
                    m_snapshot.initialDiscoveryDone = true;
                    ++m_snapshot.snapshotSeq;
                    ++m_snapshot.authoritativeSyncSeq;
                }
                NotifyUi(1U);
                continue;
            }

            if (profile.has_value())
            {
                Logger::info(L"PowerDisplay: applying profile '{}'", profile->name);
                m_manager.ApplyProfile(*profile);
                {
                    const std::lock_guard<std::mutex> lock(m_queueMutex);
                    m_lastStateDirty = true;
                    m_lastStateDirtyAt = std::chrono::steady_clock::now();
                }
                PublishSnapshot(true);
                continue;
            }

            if (write.has_value())
            {
                bool ok = false;
                if (write->isPercent)
                {
                    const int percent = static_cast<int>(write->value);
                    switch (write->vcpCode)
                    {
                    case PowerDisplayCore::kVcpBrightness:
                        ok = m_manager.SetBrightness(write->monitorId, percent);
                        break;
                    case PowerDisplayCore::kVcpContrast:
                        ok = m_manager.SetContrast(write->monitorId, percent);
                        break;
                    case PowerDisplayCore::kVcpVolume:
                        ok = m_manager.SetVolume(write->monitorId, percent);
                        break;
                    default:
                        ok = false;
                        break;
                    }
                }
                else
                {
                    ok = m_manager.SetVcpRaw(write->monitorId, write->vcpCode, write->value);
                }

                if (ok)
                {
                    const std::lock_guard<std::mutex> lock(m_queueMutex);
                    m_lastStateDirty = true;
                    m_lastStateDirtyAt = std::chrono::steady_clock::now();
                }
                else
                {
                    Logger::debug(L"PowerDisplay: VCP 0x{:02X} write failed for '{}'", write->vcpCode, write->monitorId);
                }

                auto updatedMonitors = m_manager.GetCachedMonitors();
                {
                    const std::lock_guard<std::mutex> lock(m_snapshotMutex);
                    m_snapshot.monitors = std::move(updatedMonitors);
                    auto& completed = m_snapshot.completedSeqs[write->key];
                    completed = std::max(completed, write->userSeq);
                    ++m_snapshot.snapshotSeq;
                }
                NotifyUi(0U);
            }
        }

        Logger::info("PowerDisplay hardware worker thread stopped");
    }
}
