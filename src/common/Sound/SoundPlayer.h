#pragma once

#include "SoundSynth.h"

#include <cstdint>
#include <span>

namespace PowerToys::Sound
{
    class SoundPlayer
    {
    public:
        SoundPlayer();
        ~SoundPlayer() noexcept;

        SoundPlayer(const SoundPlayer&) = delete;
        SoundPlayer& operator=(const SoundPlayer&) = delete;

        // Initializes XAudio2 lazily or eagerly. Returns false cleanly (logs once, never throws)
        // when no audio device exists or COM/XAudio2 creation fails.
        bool Initialize() noexcept;
        void Shutdown() noexcept;

        // Thread-safe. Starts engine if stopped, steals oldest active voice if all 4 are busy.
        void Play(std::span<const float> monoPcm, uint32_t sampleRate = kDefaultSampleRate) noexcept;
        void PlayPreset(SoundId id) noexcept;

        void SetMuted(bool muted) noexcept;
        bool IsMuted() const noexcept;

        void SetVolume(float volume01) noexcept; // clamped 0.0..1.0
        float GetVolume() const noexcept;

        // Waits up to timeoutMs for all active voices to drain (useful before short-lived exe exits).
        void WaitUntilDrained(uint32_t timeoutMs = 1500) noexcept;

        bool IsEngineRunning() const noexcept;
        bool IsAvailable() const noexcept;

    private:
        struct Impl;
        Impl* m_impl = nullptr;
    };
}
