#include "SoundPlayer.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <Windows.h>
#include <audioclient.h>
#include <objbase.h>
#include <wrl/client.h>
#include <xaudio2.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include <common/logger/logger.h>

#pragma comment(lib, "xaudio2.lib")
#pragma comment(lib, "ole32.lib")

namespace PowerToys::Sound
{
    namespace
    {
        constexpr size_t kVoicePoolSize = 4;
        constexpr size_t kPresetCount = static_cast<size_t>(SoundId::UiBootSplash) + 1;
        constexpr auto kIdleStopTimeout = std::chrono::milliseconds(2000);
        constexpr auto kActivePollInterval = std::chrono::milliseconds(200);
        constexpr auto kDrainPollInterval = std::chrono::milliseconds(15);

        constexpr bool IsDeviceLost(HRESULT hr) noexcept
        {
            return hr == XAUDIO2_E_DEVICE_INVALIDATED || hr == AUDCLNT_E_DEVICE_INVALIDATED;
        }

        struct ScopedComInit
        {
            bool shouldUninitialize = false;
            HRESULT hr = E_FAIL;

            ScopedComInit() noexcept
            {
                hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                if (hr == S_OK || hr == S_FALSE)
                {
                    shouldUninitialize = true;
                }
            }

            ~ScopedComInit() noexcept
            {
                if (shouldUninitialize)
                {
                    CoUninitialize();
                }
            }

            bool IsUsable() const noexcept
            {
                return SUCCEEDED(hr) || hr == RPC_E_CHANGED_MODE;
            }

            ScopedComInit(const ScopedComInit&) = delete;
            ScopedComInit& operator=(const ScopedComInit&) = delete;
        };

        constexpr WAVEFORMATEX MakeMonoFloatFormat(uint32_t sampleRate) noexcept
        {
            WAVEFORMATEX format{};
            format.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
            format.nChannels = 1;
            format.nSamplesPerSec = sampleRate;
            format.wBitsPerSample = 32;
            format.nBlockAlign = static_cast<WORD>(format.nChannels * (format.wBitsPerSample / 8));
            format.nAvgBytesPerSec = format.nSamplesPerSec * format.nBlockAlign;
            format.cbSize = 0;
            return format;
        }
    }

    struct SoundPlayer::Impl
    {
        struct VoiceSlot
        {
            IXAudio2SourceVoice* voice = nullptr;
            std::vector<float> buffer;
            uint32_t sampleRate = kDefaultSampleRate;
            uint64_t playOrder = 0;
        };

        mutable std::mutex mutex;
        std::condition_variable cv;
        std::thread watchdogThread;

        Microsoft::WRL::ComPtr<IXAudio2> xaudio2;
        IXAudio2MasteringVoice* masterVoice = nullptr;
        std::array<VoiceSlot, kVoicePoolSize> voices{};
        std::array<std::shared_ptr<const std::vector<float>>, kPresetCount> presetCache{};

        bool initAttempted = false;
        bool available = false;
        bool engineRunning = false;
        bool stopRequested = false;
        bool muted = false;
        float volume = 1.0f;
        uint64_t playSequence = 0;
        std::chrono::steady_clock::time_point lastPlayTime = std::chrono::steady_clock::now();
        std::atomic<bool> loggedInitFailure{ false };

        void LogInitFailureOnce(const char* stage, HRESULT hr) noexcept
        {
            bool expected = false;
            if (loggedInitFailure.compare_exchange_strong(expected, true))
            {
                try
                {
                    Logger::warn("SoundPlayer: {} failed with HRESULT 0x{:08X}; degrading silently.", stage, static_cast<uint32_t>(hr));
                }
                catch (...)
                {
                }
            }
        }

        void ApplyMasterGainLocked() noexcept
        {
            if (masterVoice != nullptr)
            {
                const float gain = muted ? 0.0f : volume;
                (void)masterVoice->SetVolume(gain);
            }
        }

        bool AnyVoiceActiveLocked() const noexcept
        {
            for (const VoiceSlot& slot : voices)
            {
                if (slot.voice == nullptr)
                {
                    continue;
                }
                XAUDIO2_VOICE_STATE state{};
                slot.voice->GetState(&state, XAUDIO2_VOICE_NOSAMPLESPLAYED);
                if (state.BuffersQueued > 0)
                {
                    return true;
                }
            }
            return false;
        }

        void DestroyEngineLocked() noexcept
        {
            if (xaudio2 != nullptr && engineRunning)
            {
                xaudio2->StopEngine();
            }
            engineRunning = false;

            for (VoiceSlot& slot : voices)
            {
                if (slot.voice != nullptr)
                {
                    (void)slot.voice->Stop(0);
                    (void)slot.voice->FlushSourceBuffers();
                    slot.voice->DestroyVoice();
                    slot.voice = nullptr;
                }
                slot.buffer.clear();
                slot.sampleRate = kDefaultSampleRate;
                slot.playOrder = 0;
            }

            if (masterVoice != nullptr)
            {
                masterVoice->DestroyVoice();
                masterVoice = nullptr;
            }

            xaudio2.Reset();
            available = false;
        }

        bool CreateEngineLocked(bool allowLog) noexcept
        {
            DestroyEngineLocked();

            ScopedComInit com;
            if (!com.IsUsable())
            {
                if (allowLog)
                {
                    LogInitFailureOnce("CoInitializeEx", com.hr);
                }
                return false;
            }

            Microsoft::WRL::ComPtr<IXAudio2> newEngine;
            HRESULT hr = XAudio2Create(newEngine.GetAddressOf(), 0, XAUDIO2_DEFAULT_PROCESSOR);
            if (FAILED(hr) || newEngine == nullptr)
            {
                if (allowLog)
                {
                    LogInitFailureOnce("XAudio2Create", hr);
                }
                return false;
            }

            IXAudio2MasteringVoice* newMaster = nullptr;
            hr = newEngine->CreateMasteringVoice(&newMaster, XAUDIO2_DEFAULT_CHANNELS, XAUDIO2_DEFAULT_SAMPLERATE);
            if (FAILED(hr) || newMaster == nullptr)
            {
                if (allowLog)
                {
                    LogInitFailureOnce("CreateMasteringVoice", hr);
                }
                return false;
            }

            xaudio2 = std::move(newEngine);
            masterVoice = newMaster;

            const WAVEFORMATEX format = MakeMonoFloatFormat(kDefaultSampleRate);
            for (VoiceSlot& slot : voices)
            {
                IXAudio2SourceVoice* sourceVoice = nullptr;
                hr = xaudio2->CreateSourceVoice(&sourceVoice, &format);
                if (FAILED(hr) || sourceVoice == nullptr)
                {
                    if (allowLog)
                    {
                        LogInitFailureOnce("CreateSourceVoice", hr);
                    }
                    DestroyEngineLocked();
                    return false;
                }
                slot.voice = sourceVoice;
                slot.sampleRate = kDefaultSampleRate;
                slot.playOrder = 0;
            }

            ApplyMasterGainLocked();
            available = true;
            engineRunning = true; // XAudio2 starts running upon creation.
            lastPlayTime = std::chrono::steady_clock::now();
            return true;
        }

        void EnsureWatchdogRunningLocked()
        {
            if (!watchdogThread.joinable())
            {
                stopRequested = false;
                watchdogThread = std::thread([this]() noexcept { WatchdogProc(); });
            }
        }

        void WatchdogProc() noexcept
        {
            try
            {
                std::unique_lock lock(mutex);
                while (!stopRequested)
                {
                    if (!engineRunning || xaudio2 == nullptr)
                    {
                        cv.wait(lock, [this]() noexcept { return stopRequested || (engineRunning && xaudio2 != nullptr); });
                        continue;
                    }

                    if (AnyVoiceActiveLocked())
                    {
                        lastPlayTime = std::chrono::steady_clock::now();
                        cv.wait_for(lock, kActivePollInterval, [this]() noexcept { return stopRequested || !engineRunning; });
                        continue;
                    }

                    const auto elapsed = std::chrono::steady_clock::now() - lastPlayTime;
                    if (elapsed >= kIdleStopTimeout)
                    {
                        xaudio2->StopEngine();
                        engineRunning = false;
                        continue;
                    }

                    const auto remaining = kIdleStopTimeout - std::chrono::duration_cast<std::chrono::milliseconds>(elapsed);
                    const auto waitDuration = std::max(std::chrono::milliseconds(10), remaining);
                    cv.wait_for(lock, waitDuration, [this]() noexcept { return stopRequested || !engineRunning; });
                }
            }
            catch (...)
            {
            }
        }

        bool SubmitLocked(std::span<const float> monoPcm, uint32_t sampleRate, HRESULT& outHr) noexcept
        {
            outHr = S_OK;
            if (!available || xaudio2 == nullptr || masterVoice == nullptr)
            {
                outHr = E_FAIL;
                return false;
            }

            if (!engineRunning)
            {
                outHr = xaudio2->StartEngine();
                if (FAILED(outHr))
                {
                    return false;
                }
                engineRunning = true;
            }

            VoiceSlot* targetSlot = nullptr;
            uint64_t oldestOrder = UINT64_MAX;
            for (VoiceSlot& slot : voices)
            {
                if (slot.voice == nullptr)
                {
                    continue;
                }

                XAUDIO2_VOICE_STATE state{};
                slot.voice->GetState(&state, XAUDIO2_VOICE_NOSAMPLESPLAYED);
                if (state.BuffersQueued == 0)
                {
                    targetSlot = &slot;
                    break;
                }

                if (slot.playOrder < oldestOrder)
                {
                    oldestOrder = slot.playOrder;
                    targetSlot = &slot;
                }
            }

            if (targetSlot == nullptr || targetSlot->voice == nullptr)
            {
                outHr = E_FAIL;
                return false;
            }

            (void)targetSlot->voice->Stop(0);
            (void)targetSlot->voice->FlushSourceBuffers();

            try
            {
                targetSlot->buffer.assign(monoPcm.begin(), monoPcm.end());
            }
            catch (...)
            {
                outHr = E_OUTOFMEMORY;
                return false;
            }

            if (targetSlot->sampleRate != sampleRate)
            {
                outHr = targetSlot->voice->SetSourceSampleRate(sampleRate);
                if (FAILED(outHr))
                {
                    return false;
                }
                targetSlot->sampleRate = sampleRate;
            }

            XAUDIO2_BUFFER xaudioBuffer{};
            xaudioBuffer.AudioBytes = static_cast<UINT32>(targetSlot->buffer.size() * sizeof(float));
            xaudioBuffer.pAudioData = reinterpret_cast<const BYTE*>(targetSlot->buffer.data());
            xaudioBuffer.Flags = XAUDIO2_END_OF_STREAM;

            outHr = targetSlot->voice->SubmitSourceBuffer(&xaudioBuffer);
            if (FAILED(outHr))
            {
                return false;
            }

            outHr = targetSlot->voice->Start(0);
            if (FAILED(outHr))
            {
                return false;
            }

            targetSlot->playOrder = ++playSequence;
            lastPlayTime = std::chrono::steady_clock::now();
            return true;
        }
    };

    SoundPlayer::SoundPlayer()
        : m_impl(new Impl())
    {
    }

    SoundPlayer::~SoundPlayer() noexcept
    {
        Shutdown();
        delete m_impl;
        m_impl = nullptr;
    }

    bool SoundPlayer::Initialize() noexcept
    {
        if (m_impl == nullptr)
        {
            return false;
        }

        try
        {
            std::lock_guard lock(m_impl->mutex);
            m_impl->initAttempted = true;

            if (m_impl->available && m_impl->xaudio2 != nullptr)
            {
                return true;
            }

            if (!m_impl->CreateEngineLocked(true))
            {
                return false;
            }

            m_impl->EnsureWatchdogRunningLocked();
            m_impl->cv.notify_one();
            return true;
        }
        catch (...)
        {
            return false;
        }
    }

    void SoundPlayer::Shutdown() noexcept
    {
        if (m_impl == nullptr)
        {
            return;
        }

        std::thread threadToJoin;
        try
        {
            ScopedComInit com;
            {
                std::lock_guard lock(m_impl->mutex);
                m_impl->stopRequested = true;
                m_impl->initAttempted = true;
                threadToJoin = std::move(m_impl->watchdogThread);
                m_impl->cv.notify_all();
            }

            if (threadToJoin.joinable())
            {
                threadToJoin.join();
            }

            std::lock_guard lock(m_impl->mutex);
            m_impl->DestroyEngineLocked();
        }
        catch (...)
        {
        }
    }

    void SoundPlayer::Play(std::span<const float> monoPcm, uint32_t sampleRate) noexcept
    {
        if (m_impl == nullptr || monoPcm.empty() || sampleRate == 0)
        {
            return;
        }

        if (monoPcm.size() > (static_cast<size_t>(XAUDIO2_MAX_BUFFER_BYTES) / sizeof(float)))
        {
            return;
        }

        try
        {
            std::lock_guard lock(m_impl->mutex);
            if (m_impl->muted)
            {
                return;
            }

            if (!m_impl->available)
            {
                if (m_impl->initAttempted)
                {
                    return;
                }
                m_impl->initAttempted = true;
                if (!m_impl->CreateEngineLocked(true))
                {
                    return;
                }
                m_impl->EnsureWatchdogRunningLocked();
            }

            HRESULT hr = S_OK;
            if (!m_impl->SubmitLocked(monoPcm, sampleRate, hr) && IsDeviceLost(hr))
            {
                if (m_impl->CreateEngineLocked(false))
                {
                    m_impl->EnsureWatchdogRunningLocked();
                    HRESULT retryHr = S_OK;
                    if (!m_impl->SubmitLocked(monoPcm, sampleRate, retryHr))
                    {
                        m_impl->DestroyEngineLocked();
                    }
                }
            }

            if (m_impl->engineRunning)
            {
                m_impl->cv.notify_one();
            }
        }
        catch (...)
        {
        }
    }

    void SoundPlayer::PlayPreset(SoundId id) noexcept
    {
        if (m_impl == nullptr)
        {
            return;
        }

        const size_t idx = static_cast<size_t>(id);
        if (idx >= kPresetCount)
        {
            return;
        }

        try
        {
            std::shared_ptr<const std::vector<float>> cached;
            {
                std::lock_guard lock(m_impl->mutex);
                if (m_impl->muted)
                {
                    return;
                }
                cached = m_impl->presetCache[idx];
            }

            if (cached == nullptr)
            {
                auto rendered = std::make_shared<std::vector<float>>(RenderPreset(id, kDefaultSampleRate));
                std::lock_guard lock(m_impl->mutex);
                if (m_impl->presetCache[idx] == nullptr)
                {
                    m_impl->presetCache[idx] = std::move(rendered);
                }
                cached = m_impl->presetCache[idx];
            }

            if (cached != nullptr && !cached->empty())
            {
                Play(*cached, kDefaultSampleRate);
            }
        }
        catch (...)
        {
        }
    }

    void SoundPlayer::SetMuted(bool muted) noexcept
    {
        if (m_impl == nullptr)
        {
            return;
        }

        try
        {
            std::lock_guard lock(m_impl->mutex);
            m_impl->muted = muted;
            m_impl->ApplyMasterGainLocked();
        }
        catch (...)
        {
        }
    }

    bool SoundPlayer::IsMuted() const noexcept
    {
        if (m_impl == nullptr)
        {
            return false;
        }

        try
        {
            std::lock_guard lock(m_impl->mutex);
            return m_impl->muted;
        }
        catch (...)
        {
            return false;
        }
    }

    void SoundPlayer::SetVolume(float volume01) noexcept
    {
        if (m_impl == nullptr)
        {
            return;
        }

        const float clamped = std::isfinite(volume01) ? std::clamp(volume01, 0.0f, 1.0f) : 0.0f;
        try
        {
            std::lock_guard lock(m_impl->mutex);
            m_impl->volume = clamped;
            m_impl->ApplyMasterGainLocked();
        }
        catch (...)
        {
        }
    }

    float SoundPlayer::GetVolume() const noexcept
    {
        if (m_impl == nullptr)
        {
            return 0.0f;
        }

        try
        {
            std::lock_guard lock(m_impl->mutex);
            return m_impl->volume;
        }
        catch (...)
        {
            return 0.0f;
        }
    }

    void SoundPlayer::WaitUntilDrained(uint32_t timeoutMs) noexcept
    {
        if (m_impl == nullptr)
        {
            return;
        }

        try
        {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
            for (;;)
            {
                {
                    std::lock_guard lock(m_impl->mutex);
                    if (m_impl->muted || !m_impl->available || !m_impl->engineRunning || !m_impl->AnyVoiceActiveLocked())
                    {
                        return;
                    }
                }

                const auto now = std::chrono::steady_clock::now();
                if (now >= deadline)
                {
                    return;
                }

                const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now);
                std::this_thread::sleep_for(std::min(kDrainPollInterval, std::max(std::chrono::milliseconds(1), remaining)));
            }
        }
        catch (...)
        {
        }
    }

    bool SoundPlayer::IsEngineRunning() const noexcept
    {
        if (m_impl == nullptr)
        {
            return false;
        }

        try
        {
            std::lock_guard lock(m_impl->mutex);
            return m_impl->engineRunning;
        }
        catch (...)
        {
            return false;
        }
    }

    bool SoundPlayer::IsAvailable() const noexcept
    {
        if (m_impl == nullptr)
        {
            return false;
        }

        try
        {
            std::lock_guard lock(m_impl->mutex);
            return m_impl->available;
        }
        catch (...)
        {
            return false;
        }
    }
}
