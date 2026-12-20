// Copyright (c) Microsoft Corporation
// The Microsoft Corporation licenses this file to you under the MIT license.
// See the LICENSE file in the project root for more information.

#include "OverlayWindow.h"
#include "resource.h"

#include <algorithm>
#include <array>
#include <string>
#include <string_view>

namespace DisplayToggleApp
{
    namespace
    {
        constexpr wchar_t kWindowClassName[] = L"DisplayToggleOverlayClass";
        constexpr wchar_t kWindowTitle[] = L"Display Toggle";

        constexpr UINT_PTR kTimerPollId = 1;
        constexpr UINT_PTR kTimerVerifyId = 2;
        constexpr UINT_PTR kTimerRecenterId = 3;

        constexpr UINT kPollIntervalMs = 25;
        constexpr UINT kRecenterDelayMs = 1500;
        constexpr uint64_t kDotIntervalMs = 400;
        constexpr uint64_t kFadeDurationMs = 220;
        constexpr uint64_t kSoundDrainWindowMs = 1000;
        constexpr uint32_t kSoundDrainTimeoutMs = 700;

        constexpr BYTE kMaxAlpha = 238;
        constexpr int kCornerRadius = 32;
        constexpr int kBorderWidth = 2;
        constexpr int kAccentBarHeight = 8;

        constexpr COLORREF kColorBg = RGB(20, 22, 30);
        constexpr COLORREF kColorBorder = RGB(58, 65, 84);
        constexpr COLORREF kColorPending = RGB(250, 204, 21);
        constexpr COLORREF kColorFail = RGB(248, 113, 113);
        constexpr COLORREF kColorTitle = RGB(248, 250, 252);
        constexpr COLORREF kColorSubtitle = RGB(203, 213, 225);
        constexpr COLORREF kColorMonitors = RGB(148, 163, 184);

        constexpr std::array<int, 5> kMouseButtons = {
            VK_LBUTTON,
            VK_RBUTTON,
            VK_MBUTTON,
            VK_XBUTTON1,
            VK_XBUTTON2
        };

        template <typename T>
        struct ScopedGdiObject
        {
            T handle = nullptr;

            explicit ScopedGdiObject(T h = nullptr) noexcept
                : handle(h)
            {
            }

            ~ScopedGdiObject() noexcept
            {
                if (handle != nullptr)
                {
                    DeleteObject(handle);
                }
            }

            ScopedGdiObject(const ScopedGdiObject&) = delete;
            ScopedGdiObject& operator=(const ScopedGdiObject&) = delete;

            T Get() const noexcept { return handle; }
        };

        struct ScopedMemDc
        {
            HDC dc = nullptr;

            explicit ScopedMemDc(HDC h = nullptr) noexcept
                : dc(h)
            {
            }

            ~ScopedMemDc() noexcept
            {
                if (dc != nullptr)
                {
                    DeleteDC(dc);
                }
            }

            ScopedMemDc(const ScopedMemDc&) = delete;
            ScopedMemDc& operator=(const ScopedMemDc&) = delete;

            HDC Get() const noexcept { return dc; }
        };

        struct ScopedSelectObject
        {
            HDC dc = nullptr;
            HGDIOBJ previous = nullptr;

            ScopedSelectObject(HDC targetDc, HGDIOBJ obj) noexcept
                : dc(targetDc)
                , previous((targetDc != nullptr && obj != nullptr) ? SelectObject(targetDc, obj) : nullptr)
            {
            }

            ~ScopedSelectObject() noexcept
            {
                if (dc != nullptr && previous != nullptr)
                {
                    SelectObject(dc, previous);
                }
            }

            ScopedSelectObject(const ScopedSelectObject&) = delete;
            ScopedSelectObject& operator=(const ScopedSelectObject&) = delete;
        };

        struct OverlayGeometry
        {
            int x = 0;
            int y = 0;
            int width = 520;
            int height = 200;
        };

        OverlayGeometry ComputeGeometry() noexcept
        {
            const int screenW = GetSystemMetrics(SM_CXSCREEN);
            const int screenH = GetSystemMetrics(SM_CYSCREEN);
            const int winW = std::clamp(static_cast<int>(screenW * 0.38), 520, 760);
            const int winH = std::clamp(static_cast<int>(winW * 0.36), 200, 270);
            return OverlayGeometry{
                .x = (screenW - winW) / 2,
                .y = (screenH - winH) / 2,
                .width = winW,
                .height = winH
            };
        }

        COLORREF ModeAccentColor(DisplayToggleCore::DisplayMode mode) noexcept
        {
            switch (mode)
            {
            case DisplayToggleCore::DisplayMode::PcScreen:
                return RGB(52, 211, 153);
            case DisplayToggleCore::DisplayMode::SecondScreen:
                return RGB(56, 189, 248);
            case DisplayToggleCore::DisplayMode::Extend:
                return RGB(167, 139, 250);
            case DisplayToggleCore::DisplayMode::Duplicate:
                return RGB(251, 146, 60);
            }
            return RGB(56, 189, 248);
        }

        PowerToys::Sound::SoundId ModeChimeId(DisplayToggleCore::DisplayMode mode) noexcept
        {
            switch (mode)
            {
            case DisplayToggleCore::DisplayMode::PcScreen:
                return PowerToys::Sound::SoundId::DisplayTogglePc;
            case DisplayToggleCore::DisplayMode::SecondScreen:
                return PowerToys::Sound::SoundId::DisplayToggleSecond;
            case DisplayToggleCore::DisplayMode::Extend:
                return PowerToys::Sound::SoundId::DisplayToggleExtend;
            case DisplayToggleCore::DisplayMode::Duplicate:
                return PowerToys::Sound::SoundId::DisplayToggleDuplicate;
            }
            return PowerToys::Sound::SoundId::DisplayToggleSecond;
        }

        bool IsAnyMouseButtonDown() noexcept
        {
            for (const int vk : kMouseButtons)
            {
                if ((GetAsyncKeyState(vk) & 0x8000) != 0)
                {
                    return true;
                }
            }
            return false;
        }

        std::wstring ToUpperAscii(std::wstring_view text)
        {
            std::wstring upper;
            upper.reserve(text.size());
            for (const wchar_t ch : text)
            {
                if (ch >= L'a' && ch <= L'z')
                {
                    upper.push_back(static_cast<wchar_t>(ch - L'a' + L'A'));
                }
                else
                {
                    upper.push_back(ch);
                }
            }
            return upper;
        }

        ScopedGdiObject<HFONT> MakeSegoeUiFont(int pixelHeight, int weight) noexcept
        {
            return ScopedGdiObject<HFONT>(CreateFontW(
                -pixelHeight,
                0,
                0,
                0,
                weight,
                FALSE,
                FALSE,
                FALSE,
                DEFAULT_CHARSET,
                OUT_DEFAULT_PRECIS,
                CLIP_DEFAULT_PRECIS,
                CLEARTYPE_QUALITY,
                DEFAULT_PITCH | FF_SWISS,
                L"Segoe UI"));
        }
    }

    OverlayWindow::OverlayWindow(HINSTANCE hInstance, OverlayOptions options)
        : m_hInstance(hInstance)
        , m_options(std::move(options))
        , m_verifier(m_options.targetMode, m_options.previewMode || m_options.initialLaunchSucceeded)
        , m_phase(
              m_options.previewMode
                  ? DisplayToggleCore::VerifyPhase::Succeeded
                  : (m_options.initialLaunchSucceeded
                         ? DisplayToggleCore::VerifyPhase::Switching
                         : DisplayToggleCore::VerifyPhase::Failed))
        , m_latestSnapshot(m_options.initialSnapshot)
    {
    }

    OverlayWindow::~OverlayWindow() noexcept
    {
        m_soundPlayer.Shutdown();
        if (m_classRegistered && m_hInstance != nullptr)
        {
            UnregisterClassW(kWindowClassName, m_hInstance);
            m_classRegistered = false;
        }
    }

    int OverlayWindow::Run()
    {
        if (HWND existing = FindWindowW(kWindowClassName, nullptr); existing != nullptr)
        {
            PostMessageW(existing, WM_CLOSE, 0, 0);
        }

        m_startTick = GetTickCount64();
        m_mouseArmed = !IsAnyMouseButtonDown();

        if (m_options.playSound)
        {
            (void)m_soundPlayer.Initialize();
        }

        if (!CreateOverlayWindow())
        {
            m_soundPlayer.Shutdown();
            return 1;
        }

        if (m_options.previewMode)
        {
            PlayModeChime(m_options.targetMode);
        }
        else if (!m_options.initialLaunchSucceeded)
        {
            PlayFailureChime();
        }
        else
        {
            SetTimer(m_hwnd, kTimerVerifyId, DisplayToggleCore::kVerifyIntervalMs, nullptr);
        }

        SetTimer(m_hwnd, kTimerPollId, kPollIntervalMs, nullptr);
        SetTimer(m_hwnd, kTimerRecenterId, kRecenterDelayMs, nullptr);

        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0)
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        if (m_soundStartedTick != 0)
        {
            const uint64_t sinceStart = GetTickCount64() - m_soundStartedTick;
            if (sinceStart < kSoundDrainWindowMs)
            {
                m_soundPlayer.WaitUntilDrained(kSoundDrainTimeoutMs);
            }
        }
        m_soundPlayer.Shutdown();

        return static_cast<int>(msg.wParam);
    }

    bool OverlayWindow::CreateOverlayWindow()
    {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = &OverlayWindow::WndProcStatic;
        wc.hInstance = m_hInstance;
        wc.hIcon = static_cast<HICON>(LoadImageW(
            m_hInstance,
            MAKEINTRESOURCEW(IDI_DISPLAYTOGGLE),
            IMAGE_ICON,
            GetSystemMetrics(SM_CXICON),
            GetSystemMetrics(SM_CYICON),
            LR_DEFAULTCOLOR));
        wc.hIconSm = static_cast<HICON>(LoadImageW(
            m_hInstance,
            MAKEINTRESOURCEW(IDI_DISPLAYTOGGLE),
            IMAGE_ICON,
            GetSystemMetrics(SM_CXSMICON),
            GetSystemMetrics(SM_CYSMICON),
            LR_DEFAULTCOLOR));
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = nullptr;
        wc.lpszClassName = kWindowClassName;

        if (!RegisterClassExW(&wc))
        {
            return false;
        }
        m_classRegistered = true;

        const OverlayGeometry geom = ComputeGeometry();
        constexpr DWORD kExStyle = WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT;
        constexpr DWORD kStyle = WS_POPUP | WS_VISIBLE;

        m_hwnd = CreateWindowExW(
            kExStyle,
            kWindowClassName,
            kWindowTitle,
            kStyle,
            geom.x,
            geom.y,
            geom.width,
            geom.height,
            nullptr,
            nullptr,
            m_hInstance,
            this);
        if (m_hwnd == nullptr)
        {
            return false;
        }

        m_lastWinW = geom.width;
        m_lastWinH = geom.height;
        ApplyRoundedRegion(geom.width, geom.height);
        SetLayeredWindowAttributes(m_hwnd, 0, kMaxAlpha, LWA_ALPHA);
        ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
        UpdateWindow(m_hwnd);
        return true;
    }

    void OverlayWindow::ApplyRoundedRegion(int width, int height) noexcept
    {
        if (m_hwnd == nullptr || width <= 0 || height <= 0)
        {
            return;
        }

        HRGN region = CreateRoundRectRgn(0, 0, width + 1, height + 1, kCornerRadius, kCornerRadius);
        if (region == nullptr)
        {
            return;
        }

        if (SetWindowRgn(m_hwnd, region, TRUE) == 0)
        {
            DeleteObject(region);
        }
    }

    void OverlayWindow::RecenterWindow() noexcept
    {
        if (m_hwnd == nullptr)
        {
            return;
        }

        const OverlayGeometry geom = ComputeGeometry();
        SetWindowPos(
            m_hwnd,
            HWND_TOPMOST,
            geom.x,
            geom.y,
            geom.width,
            geom.height,
            SWP_NOACTIVATE | SWP_SHOWWINDOW);

        if (geom.width != m_lastWinW || geom.height != m_lastWinH)
        {
            m_lastWinW = geom.width;
            m_lastWinH = geom.height;
            ApplyRoundedRegion(geom.width, geom.height);
        }

        InvalidateRect(m_hwnd, nullptr, FALSE);
    }

    void OverlayWindow::Paint(HDC hdc) const
    {
        RECT clientRect{};
        if (m_hwnd == nullptr || !GetClientRect(m_hwnd, &clientRect))
        {
            return;
        }

        const int width = clientRect.right - clientRect.left;
        const int height = clientRect.bottom - clientRect.top;
        if (width <= 0 || height <= 0)
        {
            return;
        }

        ScopedMemDc memDc(CreateCompatibleDC(hdc));
        ScopedGdiObject<HBITMAP> backBitmap(CreateCompatibleBitmap(hdc, width, height));
        if (memDc.Get() == nullptr || backBitmap.Get() == nullptr)
        {
            return;
        }

        ScopedSelectObject selectBitmap(memDc.Get(), backBitmap.Get());

        ScopedGdiObject<HBRUSH> bgBrush(CreateSolidBrush(kColorBg));
        FillRect(memDc.Get(), &clientRect, bgBrush.Get());

        COLORREF accentColor = kColorPending;
        if (m_phase == DisplayToggleCore::VerifyPhase::Succeeded)
        {
            accentColor = ModeAccentColor(m_options.targetMode);
        }
        else if (m_phase == DisplayToggleCore::VerifyPhase::Failed)
        {
            accentColor = kColorFail;
        }

        ScopedGdiObject<HBRUSH> accentBrush(CreateSolidBrush(accentColor));
        RECT accentRect{ 0, 0, width, kAccentBarHeight };
        FillRect(memDc.Get(), &accentRect, accentBrush.Get());

        ScopedGdiObject<HPEN> borderPen(CreatePen(PS_SOLID, kBorderWidth, kColorBorder));
        {
            ScopedSelectObject selectPen(memDc.Get(), borderPen.Get());
            ScopedSelectObject selectBrush(memDc.Get(), GetStockObject(NULL_BRUSH));
            RoundRect(memDc.Get(), 1, 1, width - 1, height - 1, kCornerRadius, kCornerRadius);
        }

        const std::wstring targetUpper = ToUpperAscii(DisplayToggleCore::ModeTitle(m_options.targetMode));
        const std::wstring_view summaryView = m_options.previewMode
            ? DisplayToggleCore::ModeTitle(m_options.targetMode)
            : (m_latestSnapshot.has_value()
                   ? DisplayToggleCore::Summary(*m_latestSnapshot)
                   : (m_phase == DisplayToggleCore::VerifyPhase::Succeeded
                          ? DisplayToggleCore::ModeTitle(m_options.targetMode)
                          : std::wstring_view{ L"No Display" }));
        const std::wstring monitorNames = m_latestSnapshot.has_value()
            ? DisplayToggleCore::FormatMonitorNames(*m_latestSnapshot)
            : std::wstring{ L"No active monitor detected" };

        std::wstring titleText;
        std::wstring subtitleText;
        switch (m_phase)
        {
        case DisplayToggleCore::VerifyPhase::Switching:
            titleText = L"SWITCHING TO " + targetUpper + std::wstring(static_cast<size_t>(m_dotCount), L'.');
            subtitleText = L"Now: " + std::wstring(summaryView);
            break;
        case DisplayToggleCore::VerifyPhase::Succeeded:
            titleText = L"\u2714  SWITCHED";
            subtitleText = std::wstring(summaryView);
            break;
        case DisplayToggleCore::VerifyPhase::Failed:
            titleText = L"\u2716  FAILED TO SWITCH TO " + targetUpper;
            subtitleText = L"Still: " + std::wstring(summaryView);
            break;
        }

        SetBkMode(memDc.Get(), TRANSPARENT);

        const int padX = 28;
        const int innerTop = kAccentBarHeight + 18;
        const int innerBottom = height - 20;
        const int usableH = std::max(60, innerBottom - innerTop);

        const int titleHeightPx = (m_phase == DisplayToggleCore::VerifyPhase::Failed)
            ? std::clamp(height / 10, 18, 25)
            : std::clamp(height / 8, 22, 30);
        const int subtitleHeightPx = std::clamp(height / 10, 18, 23);
        const int monitorsHeightPx = std::clamp(height / 13, 14, 17);

        const int titleBandH = (usableH * 40) / 100;
        const int subtitleBandH = (usableH * 28) / 100;

        RECT titleRect{ padX, innerTop, width - padX, innerTop + titleBandH };
        RECT subtitleRect{ padX, titleRect.bottom, width - padX, titleRect.bottom + subtitleBandH };
        RECT monitorsRect{ padX, subtitleRect.bottom + 4, width - padX, innerBottom };

        if (auto titleFont = MakeSegoeUiFont(titleHeightPx, FW_BOLD); titleFont.Get() != nullptr)
        {
            ScopedSelectObject selectFont(memDc.Get(), titleFont.Get());
            SetTextColor(memDc.Get(), kColorTitle);
            DrawTextW(
                memDc.Get(),
                titleText.c_str(),
                static_cast<int>(titleText.size()),
                &titleRect,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        }

        if (auto subtitleFont = MakeSegoeUiFont(subtitleHeightPx, FW_SEMIBOLD); subtitleFont.Get() != nullptr)
        {
            ScopedSelectObject selectFont(memDc.Get(), subtitleFont.Get());
            SetTextColor(memDc.Get(), kColorSubtitle);
            DrawTextW(
                memDc.Get(),
                subtitleText.c_str(),
                static_cast<int>(subtitleText.size()),
                &subtitleRect,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        }

        if (auto monitorsFont = MakeSegoeUiFont(monitorsHeightPx, FW_NORMAL); monitorsFont.Get() != nullptr)
        {
            ScopedSelectObject selectFont(memDc.Get(), monitorsFont.Get());
            SetTextColor(memDc.Get(), kColorMonitors);
            DrawTextW(
                memDc.Get(),
                monitorNames.c_str(),
                static_cast<int>(monitorNames.size()),
                &monitorsRect,
                DT_CENTER | DT_TOP | DT_WORDBREAK | DT_END_ELLIPSIS | DT_NOPREFIX);
        }

        BitBlt(hdc, 0, 0, width, height, memDc.Get(), 0, 0, SRCCOPY);
    }

    void OverlayWindow::OnPollTimer() noexcept
    {
        if (m_hwnd == nullptr)
        {
            return;
        }

        const uint64_t now = GetTickCount64();

        if (!m_fadingOut)
        {
            const bool anyDown = IsAnyMouseButtonDown();
            if (!m_mouseArmed)
            {
                if (!anyDown)
                {
                    m_mouseArmed = true;
                }
            }
            else if (anyDown)
            {
                m_fadingOut = true;
                m_fadeStartTick = now;
            }
            else if (m_phase == DisplayToggleCore::VerifyPhase::Switching)
            {
                const int newDotCount = static_cast<int>(((now - m_startTick) / kDotIntervalMs) % 3) + 1;
                if (newDotCount != m_dotCount)
                {
                    m_dotCount = newDotCount;
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
            }
        }

        if (m_fadingOut)
        {
            const uint64_t fadeElapsed = now - m_fadeStartTick;
            if (fadeElapsed >= kFadeDurationMs)
            {
                SetLayeredWindowAttributes(m_hwnd, 0, 0, LWA_ALPHA);
                DestroyWindow(m_hwnd);
                return;
            }

            const double progress = static_cast<double>(fadeElapsed) / static_cast<double>(kFadeDurationMs);
            const BYTE alpha = static_cast<BYTE>(std::clamp(static_cast<int>(kMaxAlpha * (1.0 - progress)), 0, static_cast<int>(kMaxAlpha)));
            SetLayeredWindowAttributes(m_hwnd, 0, alpha, LWA_ALPHA);
        }
    }

    void OverlayWindow::OnVerifyTimer()
    {
        if (m_hwnd == nullptr || m_options.previewMode)
        {
            return;
        }

        const uint64_t elapsedMs = GetTickCount64() - m_startTick;
        const std::optional<DisplayToggleCore::DisplaySnapshot> snapshot = DisplayToggleCore::QueryDisplaySnapshot();
        if (snapshot.has_value())
        {
            m_latestSnapshot = snapshot;
        }

        const DisplayToggleCore::VerifyTickResult result = m_verifier.Tick(snapshot, elapsedMs);
        m_phase = result.phase;

        if (result.shouldRetrySwitch)
        {
            (void)DisplayToggleCore::LaunchDisplaySwitch(m_options.targetMode);
        }
        if (result.shouldRecordMode && result.modeToRecord.has_value())
        {
            (void)DisplayToggleCore::RecordConfirmedMode(*result.modeToRecord);
        }
        if (result.shouldPlaySuccessSound)
        {
            PlayModeChime(m_options.targetMode);
        }
        if (result.shouldPlayFailureSound)
        {
            PlayFailureChime();
        }
        if (result.stopTimer)
        {
            KillTimer(m_hwnd, kTimerVerifyId);
        }

        InvalidateRect(m_hwnd, nullptr, FALSE);
    }

    void OverlayWindow::PlayModeChime(DisplayToggleCore::DisplayMode mode) noexcept
    {
        if (!m_options.playSound)
        {
            return;
        }

        m_soundStartedTick = GetTickCount64();
        m_soundPlayer.PlayPreset(ModeChimeId(mode));
    }

    void OverlayWindow::PlayFailureChime() noexcept
    {
        if (!m_options.playSound)
        {
            return;
        }

        m_soundStartedTick = GetTickCount64();
        m_soundPlayer.PlayPreset(PowerToys::Sound::SoundId::DisplayToggleFailure);
    }

    LRESULT CALLBACK OverlayWindow::WndProcStatic(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
    {
        OverlayWindow* self = nullptr;
        if (msg == WM_NCCREATE)
        {
            const auto* createStruct = reinterpret_cast<const CREATESTRUCTW*>(lParam);
            self = static_cast<OverlayWindow*>(createStruct->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            if (self != nullptr)
            {
                self->m_hwnd = hwnd;
            }
        }
        else
        {
            self = reinterpret_cast<OverlayWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        }

        if (self != nullptr)
        {
            const LRESULT result = self->WndProc(hwnd, msg, wParam, lParam);
            if (msg == WM_NCDESTROY)
            {
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
                self->m_hwnd = nullptr;
            }
            return result;
        }

        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    LRESULT OverlayWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
    {
        switch (msg)
        {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT:
        {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            if (hdc != nullptr)
            {
                Paint(hdc);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_TIMER:
            switch (wParam)
            {
            case kTimerPollId:
                OnPollTimer();
                return 0;
            case kTimerVerifyId:
                OnVerifyTimer();
                return 0;
            case kTimerRecenterId:
                KillTimer(hwnd, kTimerRecenterId);
                RecenterWindow();
                return 0;
            default:
                break;
            }
            break;

        case WM_DISPLAYCHANGE:
            RecenterWindow();
            return 0;

        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;

        case WM_DESTROY:
            KillTimer(hwnd, kTimerPollId);
            KillTimer(hwnd, kTimerVerifyId);
            KillTimer(hwnd, kTimerRecenterId);
            m_hwnd = nullptr;
            PostQuitMessage(0);
            return 0;

        default:
            break;
        }

        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}
