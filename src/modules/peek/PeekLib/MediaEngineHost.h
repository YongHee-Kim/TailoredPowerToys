#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <filesystem>
#include <memory>
#include <string>

namespace peek
{
    struct MediaState
    {
        bool hasMedia = false;
        bool ready = false;
        bool playing = false;
        bool ended = false;
        bool muted = false;
        bool hasError = false;
        double positionSec = 0.0;
        double durationSec = 0.0;
        double volume = 1.0;
        std::wstring error;
    };

    class MediaEngineHost
    {
    public:
        MediaEngineHost();
        ~MediaEngineHost();

        MediaEngineHost(const MediaEngineHost&) = delete;
        MediaEngineHost& operator=(const MediaEngineHost&) = delete;

        bool Initialize(HWND parentHwnd) noexcept;
        void Shutdown() noexcept;

        bool Open(const std::filesystem::path& path, bool autoPlay = true);
        void Close() noexcept;

        void SetBounds(const RECT& rc) noexcept;
        void Show(bool visible) noexcept;

        void Play() noexcept;
        void Pause() noexcept;
        void TogglePlayPause() noexcept;
        void Seek(double seconds) noexcept;
        void SetMuted(bool muted) noexcept;
        void SetVolume(double volume) noexcept;

        MediaState GetState() const noexcept;
        HWND GetHwnd() const noexcept;

    private:
        struct Impl;
        std::unique_ptr<Impl> m_impl;
    };
}
