// Copyright (c) Microsoft Corporation
// The Microsoft Corporation licenses this file to you under the MIT license.
// See the LICENSE file in the project root for more information.

#pragma once

#include "DisplayModels.h"
#include <common/Sound/SoundPlayer.h>

#include <cstdint>
#include <optional>

namespace DisplayToggleApp
{
    struct OverlayOptions
    {
        DisplayToggleCore::DisplayMode targetMode = DisplayToggleCore::DisplayMode::SecondScreen;
        bool previewMode = false;
        bool initialLaunchSucceeded = true;
        bool playSound = true;
        std::optional<DisplayToggleCore::DisplaySnapshot> initialSnapshot;
    };

    class OverlayWindow
    {
    public:
        OverlayWindow(HINSTANCE hInstance, OverlayOptions options);
        ~OverlayWindow() noexcept;

        OverlayWindow(const OverlayWindow&) = delete;
        OverlayWindow& operator=(const OverlayWindow&) = delete;

        int Run();

    private:
        static LRESULT CALLBACK WndProcStatic(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
        LRESULT WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

        bool CreateOverlayWindow();
        void RecenterWindow() noexcept;
        void ApplyRoundedRegion(int width, int height) noexcept;
        void Paint(HDC hdc) const;

        void OnPollTimer() noexcept;
        void OnVerifyTimer();
        void PlayModeChime(DisplayToggleCore::DisplayMode mode) noexcept;
        void PlayFailureChime() noexcept;

        HINSTANCE m_hInstance = nullptr;
        HWND m_hwnd = nullptr;
        bool m_classRegistered = false;

        OverlayOptions m_options;
        DisplayToggleCore::VerifyStateMachine m_verifier;
        DisplayToggleCore::VerifyPhase m_phase = DisplayToggleCore::VerifyPhase::Switching;
        std::optional<DisplayToggleCore::DisplaySnapshot> m_latestSnapshot;

        PowerToys::Sound::SoundPlayer m_soundPlayer;
        uint64_t m_soundStartedTick = 0;

        uint64_t m_startTick = 0;
        int m_dotCount = 1;
        bool m_mouseArmed = false;
        bool m_fadingOut = false;
        uint64_t m_fadeStartTick = 0;
        int m_lastWinW = 0;
        int m_lastWinH = 0;
    };
}
