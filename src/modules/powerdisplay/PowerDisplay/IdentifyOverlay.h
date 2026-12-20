// Copyright (c) Microsoft Corporation
// The Microsoft Corporation licenses this file to you under the MIT license.
// See the LICENSE file in the project root for more information.

#pragma once

#include <DisplayModels.h>

#include <vector>

namespace PowerDisplayApp
{
    class IdentifyOverlay
    {
    public:
        IdentifyOverlay() = default;
        ~IdentifyOverlay();

        IdentifyOverlay(const IdentifyOverlay&) = delete;
        IdentifyOverlay& operator=(const IdentifyOverlay&) = delete;

        void Show(const std::vector<PowerDisplayCore::MonitorState>& monitors, HINSTANCE hInstance, bool darkMode);
        void Dismiss() noexcept;

    private:
        struct BadgeWindow
        {
            HWND hwnd = nullptr;
            int displayIndex = 1;
            UINT dpi = 96;
            bool darkMode = true;
        };

        static LRESULT CALLBACK BadgeWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
        static void PaintBadge(HWND hwnd, const BadgeWindow& info);

        HINSTANCE m_hInstance = nullptr;
        bool m_classRegistered = false;
        std::vector<BadgeWindow*> m_windows;
    };
}
