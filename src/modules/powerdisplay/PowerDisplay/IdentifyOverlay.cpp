// Copyright (c) Microsoft Corporation
// The Microsoft Corporation licenses this file to you under the MIT license.
// See the LICENSE file in the project root for more information.

#include "pch.h"
#include "IdentifyOverlay.h"

#include <common/Display/dpi_aware.h>
#include <common/Themes/windows_colors.h>

namespace PowerDisplayApp
{
    namespace
    {
        constexpr wchar_t kBadgeClassName[] = L"PowerToys_PowerDisplay_IdentifyBadge";
        constexpr UINT_PTR kDismissTimerId = 1;
        constexpr UINT kDisplayDurationMs = 2500;
        constexpr int kBadgeLogicalWidth = 180;
        constexpr int kBadgeLogicalHeight = 132;
        constexpr int kBadgeLogicalRadius = 20;
        constexpr int kBadgeFontLogicalPt = 64;
        constexpr BYTE kBadgeAlpha = 232;

        IdentifyOverlay* g_activeOverlay = nullptr;

        struct EnumRectEntry
        {
            HMONITOR hMonitor = nullptr;
            RECT rect{};
        };

        BOOL CALLBACK EnumMonitorRectProc(HMONITOR hMonitor, HDC, LPRECT, LPARAM lParam)
        {
            auto* list = reinterpret_cast<std::vector<EnumRectEntry>*>(lParam);
            if (list == nullptr)
            {
                return FALSE;
            }
            MONITORINFO mi{};
            mi.cbSize = sizeof(mi);
            if (GetMonitorInfoW(hMonitor, &mi))
            {
                list->push_back(EnumRectEntry{ hMonitor, mi.rcMonitor });
            }
            return TRUE;
        }
    }

    IdentifyOverlay::~IdentifyOverlay()
    {
        Dismiss();
        if (m_classRegistered && m_hInstance != nullptr)
        {
            UnregisterClassW(kBadgeClassName, m_hInstance);
            m_classRegistered = false;
        }
    }

    void IdentifyOverlay::Show(const std::vector<PowerDisplayCore::MonitorState>& monitors, HINSTANCE hInstance, bool darkMode)
    {
        Dismiss();

        if (!m_classRegistered)
        {
            WNDCLASSEXW wc{};
            wc.cbSize = sizeof(wc);
            wc.style = CS_HREDRAW | CS_VREDRAW;
            wc.lpfnWndProc = BadgeWndProc;
            wc.hInstance = hInstance;
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.lpszClassName = kBadgeClassName;
            if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
            {
                return;
            }
            m_hInstance = hInstance;
            m_classRegistered = true;
        }

        struct Target
        {
            RECT rect{};
            int displayIndex = 1;
            UINT dpi = DPIAware::DEFAULT_DPI;
        };

        std::vector<Target> targets;
        if (!monitors.empty())
        {
            targets.reserve(monitors.size());
            int fallbackIndex = 1;
            for (const auto& mon : monitors)
            {
                if (IsRectEmpty(&mon.monitorRect))
                {
                    ++fallbackIndex;
                    continue;
                }
                const POINT center{
                    (mon.monitorRect.left + mon.monitorRect.right) / 2,
                    (mon.monitorRect.top + mon.monitorRect.bottom) / 2
                };
                HMONITOR hMon = MonitorFromPoint(center, MONITOR_DEFAULTTONEAREST);
                UINT dpi = DPIAware::DEFAULT_DPI;
                if (hMon != nullptr)
                {
                    DPIAware::GetScreenDPIForMonitor(hMon, dpi);
                }
                targets.push_back(Target{
                    .rect = mon.monitorRect,
                    .displayIndex = mon.displayIndex > 0 ? mon.displayIndex : fallbackIndex,
                    .dpi = dpi
                });
                ++fallbackIndex;
            }
        }

        if (targets.empty())
        {
            std::vector<EnumRectEntry> enumerated;
            EnumDisplayMonitors(nullptr, nullptr, EnumMonitorRectProc, reinterpret_cast<LPARAM>(&enumerated));
            int index = 1;
            for (const auto& item : enumerated)
            {
                UINT dpi = DPIAware::DEFAULT_DPI;
                DPIAware::GetScreenDPIForMonitor(item.hMonitor, dpi);
                targets.push_back(Target{
                    .rect = item.rect,
                    .displayIndex = index++,
                    .dpi = dpi
                });
            }
        }

        g_activeOverlay = this;
        for (const auto& target : targets)
        {
            const float scale = static_cast<float>(target.dpi) / static_cast<float>(DPIAware::DEFAULT_DPI);
            const int width = static_cast<int>(std::lround(kBadgeLogicalWidth * scale));
            const int height = static_cast<int>(std::lround(kBadgeLogicalHeight * scale));
            const int radius = static_cast<int>(std::lround(kBadgeLogicalRadius * scale));
            const int x = target.rect.left + ((target.rect.right - target.rect.left) - width) / 2;
            const int y = target.rect.top + ((target.rect.bottom - target.rect.top) - height) / 2;

            auto info = std::make_unique<BadgeWindow>();
            info->displayIndex = target.displayIndex;
            info->dpi = target.dpi;
            info->darkMode = darkMode;

            constexpr DWORD kExStyle = WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE;
            HWND hwnd = CreateWindowExW(
                kExStyle,
                kBadgeClassName,
                L"",
                WS_POPUP,
                x,
                y,
                width,
                height,
                nullptr,
                nullptr,
                hInstance,
                info.get());

            if (hwnd == nullptr)
            {
                continue;
            }

            info->hwnd = hwnd;
            SetLayeredWindowAttributes(hwnd, 0, kBadgeAlpha, LWA_ALPHA);

            if (HRGN rgn = CreateRoundRectRgn(0, 0, width + 1, height + 1, radius * 2, radius * 2); rgn != nullptr)
            {
                SetWindowRgn(hwnd, rgn, TRUE);
            }

            ShowWindow(hwnd, SW_SHOWNOACTIVATE);
            UpdateWindow(hwnd);
            m_windows.push_back(info.release());
        }

        if (!m_windows.empty())
        {
            SetTimer(m_windows.front()->hwnd, kDismissTimerId, kDisplayDurationMs, nullptr);
        }
        else
        {
            g_activeOverlay = nullptr;
        }
    }

    void IdentifyOverlay::Dismiss() noexcept
    {
        if (g_activeOverlay == this)
        {
            g_activeOverlay = nullptr;
        }

        auto windows = std::move(m_windows);
        m_windows.clear();

        for (size_t i = 0; i < windows.size(); ++i)
        {
            BadgeWindow* entry = windows[i];
            if (entry != nullptr)
            {
                if (entry->hwnd != nullptr && IsWindow(entry->hwnd))
                {
                    if (i == 0)
                    {
                        KillTimer(entry->hwnd, kDismissTimerId);
                    }
                    DestroyWindow(entry->hwnd);
                }
                delete entry;
            }
        }
    }

    void IdentifyOverlay::PaintBadge(HWND hwnd, const BadgeWindow& info)
    {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        if (hdc == nullptr)
        {
            return;
        }

        RECT rc{};
        GetClientRect(hwnd, &rc);

        const float scale = static_cast<float>(info.dpi) / static_cast<float>(DPIAware::DEFAULT_DPI);
        const int radius = static_cast<int>(std::lround(kBadgeLogicalRadius * scale));
        const int borderWidth = std::max(1, static_cast<int>(std::lround(2.0f * scale)));

        const COLORREF bgColor = info.darkMode ? RGB(28, 28, 32) : RGB(248, 248, 252);
        const COLORREF textColor = info.darkMode ? RGB(245, 245, 250) : RGB(22, 22, 28);
        const DWORD accentRgb = WindowsColors::rgb_color(WindowsColors::get_accent_color());
        const COLORREF borderColor = static_cast<COLORREF>(accentRgb);

        wil::unique_hbrush bgBrush(CreateSolidBrush(bgColor));
        FillRect(hdc, &rc, bgBrush.get());

        wil::unique_hpen borderPen(CreatePen(PS_SOLID, borderWidth, borderColor));
        HGDIOBJ oldPen = SelectObject(hdc, borderPen.get());
        HGDIOBJ oldBrush = SelectObject(hdc, GetStockObject(NULL_BRUSH));
        RoundRect(hdc, borderWidth / 2, borderWidth / 2, rc.right - borderWidth / 2, rc.bottom - borderWidth / 2, radius * 2, radius * 2);
        SelectObject(hdc, oldBrush);
        SelectObject(hdc, oldPen);

        const int fontHeight = -MulDiv(kBadgeFontLogicalPt, static_cast<int>(info.dpi), 72);
        wil::unique_hfont font(CreateFontW(
            fontHeight,
            0,
            0,
            0,
            FW_BOLD,
            FALSE,
            FALSE,
            FALSE,
            DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS,
            CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY,
            DEFAULT_PITCH | FF_SWISS,
            L"Segoe UI"));

        HGDIOBJ oldFont = font ? SelectObject(hdc, font.get()) : nullptr;
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, textColor);

        const std::wstring label = std::format(L"#{}", info.displayIndex);
        DrawTextW(hdc, label.c_str(), static_cast<int>(label.size()), &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

        if (oldFont != nullptr)
        {
            SelectObject(hdc, oldFont);
        }

        EndPaint(hwnd, &ps);
    }

    LRESULT CALLBACK IdentifyOverlay::BadgeWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
    {
        if (msg == WM_NCCREATE)
        {
            const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
            if (cs != nullptr && cs->lpCreateParams != nullptr)
            {
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            }
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }

        auto* info = reinterpret_cast<BadgeWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        switch (msg)
        {
        case WM_PAINT:
            if (info != nullptr)
            {
                PaintBadge(hwnd, *info);
                return 0;
            }
            break;
        case WM_ERASEBKGND:
            return 1;
        case WM_TIMER:
            if (wParam == kDismissTimerId && g_activeOverlay != nullptr)
            {
                g_activeOverlay->Dismiss();
                return 0;
            }
            break;
        default:
            break;
        }

        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}
