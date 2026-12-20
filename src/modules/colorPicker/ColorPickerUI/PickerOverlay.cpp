#include "pch.h"
#include "PickerOverlay.h"

#include <common/Display/dpi_aware.h>
#include <common/logger/logger.h>
#include <common/Themes/windows_colors.h>

#include <algorithm>
#include <atomic>
#include <cmath>

namespace ColorPickerUI
{
    namespace
    {
        constexpr wchar_t kOverlayClassName[] = L"PowerToys_ColorPicker_Overlay";
        constexpr DWORD kOcrNormal = 32512;
        constexpr DWORD kOcrIBeam = 32513;
        constexpr DWORD kOcrCross = 32515;
        constexpr DWORD kOcrHand = 32649;

        constexpr float kCardWidthDip = 188.0f;
        constexpr float kMagnifierSizeDip = 168.0f;
        constexpr float kPaddingDip = 10.0f;
        constexpr float kFooterHeightBaseDip = 44.0f;
        constexpr float kFooterHeightWithNameDip = 62.0f;
        constexpr int kCursorOffsetPx = 22;

        std::atomic<HHOOK> g_mouseHook{ nullptr };
        std::atomic<HHOOK> g_keyboardHook{ nullptr };
        std::atomic<HWND> g_overlayHwnd{ nullptr };
        std::atomic<bool> g_cursorOverridden{ false };
        std::atomic<int> g_swallowUpMask{ 0 };

        void UnhookStatic(std::atomic<HHOOK>& hookSlot) noexcept
        {
            HHOOK hook = hookSlot.exchange(nullptr);
            if (hook != nullptr)
            {
                UnhookWindowsHookEx(hook);
            }
        }

        void RestoreCursorsStatic() noexcept
        {
            if (g_cursorOverridden.exchange(false))
            {
                SystemParametersInfoW(SPI_SETCURSORS, 0, nullptr, 0);
            }
        }

        constexpr float CardHeightDip(bool showColorName) noexcept
        {
            return kPaddingDip + kMagnifierSizeDip + 8.0f +
                   (showColorName ? kFooterHeightWithNameDip : kFooterHeightBaseDip) +
                   kPaddingDip;
        }

        int DipToPx(float dip, UINT dpi) noexcept
        {
            return static_cast<int>(std::lround((dip * static_cast<float>(dpi)) / 96.0f));
        }

        D2D1_COLOR_F ToD2DColor(ColorPickerCore::RgbColor c, float a = 1.0f) noexcept
        {
            return D2D1::ColorF(c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, a);
        }

        D2D1_COLOR_F ContrastBorder(ColorPickerCore::RgbColor c) noexcept
        {
            const float luma = (0.299f * c.r) + (0.587f * c.g) + (0.114f * c.b);
            return (luma > 140.0f) ? D2D1::ColorF(0.08f, 0.08f, 0.08f, 0.9f) : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.95f);
        }
    }

    PickerOverlay::PickerOverlay(
        HINSTANCE instance,
        ID2D1Factory* d2dFactory,
        IDWriteFactory* dwriteFactory,
        CompletionCallback onComplete) :
        m_instance(instance),
        m_d2dFactory(d2dFactory),
        m_dwriteFactory(dwriteFactory),
        m_onComplete(std::move(onComplete))
    {
    }

    PickerOverlay::~PickerOverlay()
    {
        Stop();
        ReleaseRenderResources();
        if (m_hwnd != nullptr)
        {
            DestroyWindow(m_hwnd);
            m_hwnd = nullptr;
        }
    }

    void PickerOverlay::EmergencyRestore() noexcept
    {
        g_overlayHwnd.store(nullptr);
        g_swallowUpMask.store(0);
        UnhookStatic(g_mouseHook);
        UnhookStatic(g_keyboardHook);
        RestoreCursorsStatic();
    }

    void PickerOverlay::UpdateSettings(const ColorPickerCore::ColorPickerSettings& settings)
    {
        m_settings = settings;
        if (m_active && m_hwnd != nullptr)
        {
            RepositionNearCursor(m_lastCursor);
            Render();
        }
    }

    bool PickerOverlay::EnsureWindowCreated()
    {
        if (m_hwnd != nullptr)
        {
            return true;
        }

        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = WindowProc;
        wc.hInstance = m_instance;
        wc.lpszClassName = kOverlayClassName;
        wc.hCursor = LoadCursorW(nullptr, IDC_CROSS);
        if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        {
            Logger::error(L"Failed to register ColorPicker overlay class: {}", GetLastError());
            return false;
        }

        const int w = DipToPx(kCardWidthDip, m_dpi);
        const int h = DipToPx(CardHeightDip(m_settings.showColorName), m_dpi);

        m_hwnd = CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            kOverlayClassName,
            L"",
            WS_POPUP,
            0,
            0,
            w,
            h,
            nullptr,
            nullptr,
            m_instance,
            this);
        if (m_hwnd == nullptr)
        {
            Logger::error(L"Failed to create ColorPicker overlay window: {}", GetLastError());
            return false;
        }

        // Exclude magnifier card from its own BitBlt capture.
        SetWindowDisplayAffinity(m_hwnd, WDA_EXCLUDEFROMCAPTURE);

        // Windows 11 rounded corners.
        const DWORD cornerPref = DWMWCP_ROUND;
        DwmSetWindowAttribute(m_hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &cornerPref, sizeof(cornerPref));

        return true;
    }

    void PickerOverlay::EnsureRenderResources()
    {
        if (m_hwnd == nullptr || m_d2dFactory == nullptr || m_dwriteFactory == nullptr)
        {
            return;
        }

        if (!m_renderTarget)
        {
            RECT rc{};
            GetClientRect(m_hwnd, &rc);
            const D2D1_SIZE_U size = D2D1::SizeU(
                static_cast<UINT32>(std::max<LONG>(1, rc.right - rc.left)),
                static_cast<UINT32>(std::max<LONG>(1, rc.bottom - rc.top)));
            const D2D1_RENDER_TARGET_PROPERTIES rtProps = D2D1::RenderTargetProperties(
                D2D1_RENDER_TARGET_TYPE_DEFAULT,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
                static_cast<float>(m_dpi),
                static_cast<float>(m_dpi));
            const D2D1_HWND_RENDER_TARGET_PROPERTIES hwndProps = D2D1::HwndRenderTargetProperties(m_hwnd, size);

            HRESULT hr = m_d2dFactory->CreateHwndRenderTarget(rtProps, hwndProps, m_renderTarget.put());
            if (FAILED(hr))
            {
                Logger::error(L"Failed to create ColorPicker overlay render target: 0x{:08X}", static_cast<unsigned long>(hr));
                return;
            }
            m_renderTarget->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
            m_brush.reset();
            m_captureBitmap.reset();
            m_capturedSampleSize = 0;
        }

        if (!m_brush && m_renderTarget)
        {
            m_renderTarget->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White), m_brush.put());
        }

        if (!m_valueTextFormat)
        {
            m_dwriteFactory->CreateTextFormat(
                L"Consolas",
                nullptr,
                DWRITE_FONT_WEIGHT_SEMI_BOLD,
                DWRITE_FONT_STYLE_NORMAL,
                DWRITE_FONT_STRETCH_NORMAL,
                12.5f,
                L"en-US",
                m_valueTextFormat.put());
            if (m_valueTextFormat)
            {
                m_valueTextFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            }
        }

        if (!m_badgeTextFormat)
        {
            m_dwriteFactory->CreateTextFormat(
                L"Segoe UI Variable Text",
                nullptr,
                DWRITE_FONT_WEIGHT_SEMI_BOLD,
                DWRITE_FONT_STYLE_NORMAL,
                DWRITE_FONT_STRETCH_NORMAL,
                10.5f,
                L"en-US",
                m_badgeTextFormat.put());
            if (m_badgeTextFormat)
            {
                m_badgeTextFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                m_badgeTextFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            }
        }

        if (!m_nameTextFormat)
        {
            m_dwriteFactory->CreateTextFormat(
                L"Segoe UI Variable Text",
                nullptr,
                DWRITE_FONT_WEIGHT_NORMAL,
                DWRITE_FONT_STYLE_NORMAL,
                DWRITE_FONT_STRETCH_NORMAL,
                11.0f,
                L"en-US",
                m_nameTextFormat.put());
            if (m_nameTextFormat)
            {
                m_nameTextFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            }
        }
    }

    void PickerOverlay::ReleaseRenderResources() noexcept
    {
        m_captureBitmap.reset();
        m_brush.reset();
        m_renderTarget.reset();
        m_capturedSampleSize = 0;
    }

    bool PickerOverlay::Start(const ColorPickerCore::ColorPickerSettings& settings)
    {
        m_settings = settings;
        if (m_active)
        {
            Stop();
        }

        POINT cursor{};
        GetCursorPos(&cursor);
        m_lastCursor = cursor;
        DPIAware::GetScreenDPIForPoint(cursor, m_dpi);

        if (!EnsureWindowCreated())
        {
            return false;
        }

        m_active = true;
        g_swallowUpMask.store(0);
        g_overlayHwnd.store(m_hwnd);

        ApplyCustomCursor();
        InstallHooks();

        RepositionNearCursor(cursor);
        CaptureScreenAround(cursor);
        ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
        SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        Render();

        return true;
    }

    void PickerOverlay::Stop() noexcept
    {
        const bool wasActive = m_active;
        m_active = false;
        g_overlayHwnd.store(nullptr);
        g_swallowUpMask.store(0);

        UninstallHooks();
        RestoreSystemCursors();

        if (wasActive && m_hwnd != nullptr)
        {
            ShowWindow(m_hwnd, SW_HIDE);
        }
    }

    void PickerOverlay::InstallHooks() noexcept
    {
        UninstallHooks();

        HHOOK mouseHook = SetWindowsHookExW(WH_MOUSE_LL, MouseHookProc, m_instance, 0);
        if (mouseHook != nullptr)
        {
            g_mouseHook.store(mouseHook);
        }
        else
        {
            Logger::error(L"Failed to install WH_MOUSE_LL hook: {}", GetLastError());
        }

        HHOOK kbHook = SetWindowsHookExW(WH_KEYBOARD_LL, KeyboardHookProc, m_instance, 0);
        if (kbHook != nullptr)
        {
            g_keyboardHook.store(kbHook);
        }
        else
        {
            Logger::error(L"Failed to install WH_KEYBOARD_LL hook: {}", GetLastError());
        }
    }

    void PickerOverlay::UninstallHooks() noexcept
    {
        UnhookStatic(g_mouseHook);
        UnhookStatic(g_keyboardHook);
    }

    void PickerOverlay::ApplyCustomCursor() noexcept
    {
        if (!m_settings.changeCursor)
        {
            return;
        }

        HCURSOR loaded = static_cast<HCURSOR>(LoadImageW(
            nullptr,
            L"Assets\\ColorPicker\\colorPicker.cur",
            IMAGE_CURSOR,
            0,
            0,
            LR_LOADFROMFILE | LR_DEFAULTSIZE));
        if (loaded == nullptr)
        {
            Logger::warn(L"Failed to load Assets\\ColorPicker\\colorPicker.cur: {}", GetLastError());
            return;
        }

        constexpr std::array<DWORD, 4> kCursorIds{ kOcrNormal, kOcrIBeam, kOcrCross, kOcrHand };
        bool anyApplied = false;
        for (const DWORD id : kCursorIds)
        {
            HCURSOR copy = CopyCursor(loaded);
            if (copy != nullptr)
            {
                if (SetSystemCursor(copy, id))
                {
                    anyApplied = true;
                }
                else
                {
                    DestroyCursor(copy);
                }
            }
        }
        DestroyCursor(loaded);

        if (anyApplied)
        {
            g_cursorOverridden.store(true);
        }
    }

    void PickerOverlay::RestoreSystemCursors() noexcept
    {
        RestoreCursorsStatic();
    }

    void PickerOverlay::HandleCursorMove() noexcept
    {
        if (!m_active)
        {
            return;
        }

        POINT cursor{};
        if (!GetCursorPos(&cursor))
        {
            return;
        }

        m_lastCursor = cursor;
        RepositionNearCursor(cursor);
        CaptureScreenAround(cursor);
        Render();
    }

    void PickerOverlay::HandleWheel(int delta) noexcept
    {
        if (!m_active)
        {
            return;
        }

        if (delta > 0)
        {
            m_zoomIndex = (m_zoomIndex + 1) % kZoomLevels.size();
        }
        else if (delta < 0)
        {
            m_zoomIndex = (m_zoomIndex + kZoomLevels.size() - 1) % kZoomLevels.size();
        }

        CaptureScreenAround(m_lastCursor);
        Render();
    }

    void PickerOverlay::HandleClick(int buttonIndex) noexcept
    {
        if (!m_active)
        {
            return;
        }

        // Capture exact pixel at cursor before tearing down overlay.
        CaptureScreenAround(m_lastCursor);
        const ColorPickerCore::RgbColor pickedColor = m_currentColor;

        ColorPickerCore::ClickAction action = ColorPickerCore::ClickAction::Close;
        switch (buttonIndex)
        {
        case 0:
            action = m_settings.primaryClickAction;
            break;
        case 1:
            action = m_settings.middleClickAction;
            break;
        case 2:
            action = m_settings.secondaryClickAction;
            break;
        default:
            action = ColorPickerCore::ClickAction::Close;
            break;
        }

        // Always unhook & restore cursor before invoking callback.
        Stop();

        if (m_onComplete)
        {
            m_onComplete(action, pickedColor);
        }
    }

    void PickerOverlay::RepositionNearCursor(POINT cursor) noexcept
    {
        if (m_hwnd == nullptr)
        {
            return;
        }

        UINT newDpi = 96;
        DPIAware::GetScreenDPIForPoint(cursor, newDpi);
        if (newDpi == 0)
        {
            newDpi = 96;
        }
        const bool dpiChanged = (newDpi != m_dpi);
        m_dpi = newDpi;

        const int w = DipToPx(kCardWidthDip, m_dpi);
        const int h = DipToPx(CardHeightDip(m_settings.showColorName), m_dpi);
        const int offset = DipToPx(static_cast<float>(kCursorOffsetPx), m_dpi);

        MONITORINFO mi{ sizeof(mi) };
        HMONITOR mon = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
        int x = cursor.x + offset;
        int y = cursor.y + offset;

        if (mon != nullptr && GetMonitorInfoW(mon, &mi))
        {
            if (x + w > mi.rcWork.right)
            {
                x = cursor.x - offset - w;
            }
            if (y + h > mi.rcWork.bottom)
            {
                y = cursor.y - offset - h;
            }
            x = std::clamp<int>(x, mi.rcWork.left, std::max<LONG>(mi.rcWork.left, mi.rcWork.right - w));
            y = std::clamp<int>(y, mi.rcWork.top, std::max<LONG>(mi.rcWork.top, mi.rcWork.bottom - h));
        }

        SetWindowPos(m_hwnd, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE);

        if (m_renderTarget)
        {
            if (dpiChanged)
            {
                m_renderTarget->SetDpi(static_cast<float>(m_dpi), static_cast<float>(m_dpi));
            }
            m_renderTarget->Resize(D2D1::SizeU(static_cast<UINT32>(w), static_cast<UINT32>(h)));
        }
    }

    void PickerOverlay::CaptureScreenAround(POINT cursor) noexcept
    {
        const int sampleSize = kSampleCounts[m_zoomIndex];
        const int half = sampleSize / 2;

        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = sampleSize;
        bmi.bmiHeader.biHeight = -sampleSize; // top-down
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        HDC screenDc = GetDC(nullptr);
        if (screenDc == nullptr)
        {
            return;
        }

        HDC memDc = CreateCompatibleDC(screenDc);
        void* bits = nullptr;
        HBITMAP dib = (memDc != nullptr) ? CreateDIBSection(memDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
        if (memDc == nullptr || dib == nullptr || bits == nullptr)
        {
            if (dib != nullptr)
            {
                DeleteObject(dib);
            }
            if (memDc != nullptr)
            {
                DeleteDC(memDc);
            }
            ReleaseDC(nullptr, screenDc);
            return;
        }

        HGDIOBJ oldObj = SelectObject(memDc, dib);
        BitBlt(memDc, 0, 0, sampleSize, sampleSize, screenDc, cursor.x - half, cursor.y - half, SRCCOPY | CAPTUREBLT);

        const size_t pixelCount = static_cast<size_t>(sampleSize) * static_cast<size_t>(sampleSize);
        m_capturePixels.resize(pixelCount);
        const uint32_t* src = static_cast<const uint32_t*>(bits);
        for (size_t i = 0; i < pixelCount; ++i)
        {
            m_capturePixels[i] = src[i] | 0xFF000000u;
        }

        const uint32_t centerPixel = m_capturePixels[(static_cast<size_t>(half) * static_cast<size_t>(sampleSize)) + static_cast<size_t>(half)];
        m_currentColor.b = static_cast<uint8_t>(centerPixel & 0xFFu);
        m_currentColor.g = static_cast<uint8_t>((centerPixel >> 8) & 0xFFu);
        m_currentColor.r = static_cast<uint8_t>((centerPixel >> 16) & 0xFFu);
        m_currentColor.a = 255;

        SelectObject(memDc, oldObj);
        DeleteObject(dib);
        DeleteDC(memDc);
        ReleaseDC(nullptr, screenDc);

        EnsureRenderResources();
        if (m_renderTarget)
        {
            if (!m_captureBitmap || m_capturedSampleSize != sampleSize)
            {
                m_captureBitmap.reset();
                const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
                    D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
                if (SUCCEEDED(m_renderTarget->CreateBitmap(
                        D2D1::SizeU(static_cast<UINT32>(sampleSize), static_cast<UINT32>(sampleSize)),
                        m_capturePixels.data(),
                        static_cast<UINT32>(sampleSize * sizeof(uint32_t)),
                        props,
                        m_captureBitmap.put())))
                {
                    m_capturedSampleSize = sampleSize;
                }
            }
            else
            {
                const D2D1_RECT_U destRect = D2D1::RectU(0, 0, static_cast<UINT32>(sampleSize), static_cast<UINT32>(sampleSize));
                m_captureBitmap->CopyFromMemory(&destRect, m_capturePixels.data(), static_cast<UINT32>(sampleSize * sizeof(uint32_t)));
            }
        }
    }

    void PickerOverlay::Render() noexcept
    {
        if (!m_active)
        {
            return;
        }

        EnsureRenderResources();
        if (!m_renderTarget || !m_brush)
        {
            return;
        }

        const bool isDark = WindowsColors::is_dark_mode();
        const D2D1_COLOR_F bgColor = isDark ? D2D1::ColorF(0.12f, 0.12f, 0.13f, 1.0f) : D2D1::ColorF(0.97f, 0.97f, 0.98f, 1.0f);
        const D2D1_COLOR_F borderColor = isDark ? D2D1::ColorF(0.28f, 0.28f, 0.31f, 1.0f) : D2D1::ColorF(0.78f, 0.78f, 0.82f, 1.0f);
        const D2D1_COLOR_F textColor = isDark ? D2D1::ColorF(0.96f, 0.96f, 0.97f, 1.0f) : D2D1::ColorF(0.10f, 0.10f, 0.12f, 1.0f);
        const D2D1_COLOR_F mutedText = isDark ? D2D1::ColorF(0.70f, 0.70f, 0.74f, 1.0f) : D2D1::ColorF(0.38f, 0.38f, 0.42f, 1.0f);
        const D2D1_COLOR_F badgeBg = isDark ? D2D1::ColorF(0.22f, 0.22f, 0.25f, 1.0f) : D2D1::ColorF(0.88f, 0.88f, 0.92f, 1.0f);

        m_renderTarget->BeginDraw();
        m_renderTarget->Clear(bgColor);

        const float cardH = CardHeightDip(m_settings.showColorName);
        const D2D1_RECT_F cardRect = D2D1::RectF(0.5f, 0.5f, kCardWidthDip - 0.5f, cardH - 0.5f);
        m_brush->SetColor(borderColor);
        m_renderTarget->DrawRectangle(cardRect, m_brush.get(), 1.0f);

        // Magnifier region
        const D2D1_RECT_F magRect = D2D1::RectF(
            kPaddingDip,
            kPaddingDip,
            kPaddingDip + kMagnifierSizeDip,
            kPaddingDip + kMagnifierSizeDip);

        if (m_captureBitmap)
        {
            m_renderTarget->DrawBitmap(
                m_captureBitmap.get(),
                magRect,
                1.0f,
                D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
        }

        const int zoom = kZoomLevels[m_zoomIndex];
        const int sampleSize = kSampleCounts[m_zoomIndex];
        const float cellSize = kMagnifierSizeDip / static_cast<float>(sampleSize);

        // Draw crisp pixel grid when zoom >= 2
        if (zoom >= 2)
        {
            const float gridAlpha = (zoom == 2) ? 0.14f : (zoom == 4 ? 0.22f : 0.30f);
            m_brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, gridAlpha));
            for (int i = 1; i < sampleSize; ++i)
            {
                const float x = magRect.left + (static_cast<float>(i) * cellSize);
                const float y = magRect.top + (static_cast<float>(i) * cellSize);
                m_renderTarget->DrawLine(D2D1::Point2F(x, magRect.top), D2D1::Point2F(x, magRect.bottom), m_brush.get(), 0.5f);
                m_renderTarget->DrawLine(D2D1::Point2F(magRect.left, y), D2D1::Point2F(magRect.right, y), m_brush.get(), 0.5f);
            }
        }

        // Highlight exact center pixel square
        const int half = sampleSize / 2;
        const float cx = magRect.left + (static_cast<float>(half) * cellSize);
        const float cy = magRect.top + (static_cast<float>(half) * cellSize);
        const float boxSize = std::max(cellSize, 5.0f);
        const float bx = (cx + (cellSize * 0.5f)) - (boxSize * 0.5f);
        const float by = (cy + (cellSize * 0.5f)) - (boxSize * 0.5f);
        const D2D1_RECT_F centerOuter = D2D1::RectF(bx - 1.0f, by - 1.0f, bx + boxSize + 1.0f, by + boxSize + 1.0f);
        const D2D1_RECT_F centerInner = D2D1::RectF(bx, by, bx + boxSize, by + boxSize);

        m_brush->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.85f));
        m_renderTarget->DrawRectangle(centerOuter, m_brush.get(), 1.5f);
        m_brush->SetColor(ContrastBorder(m_currentColor));
        m_renderTarget->DrawRectangle(centerInner, m_brush.get(), 1.5f);

        // Magnifier frame border
        m_brush->SetColor(borderColor);
        m_renderTarget->DrawRectangle(magRect, m_brush.get(), 1.0f);

        // Zoom badge inside top-right corner of magnifier
        const D2D1_ROUNDED_RECT badgeRect = D2D1::RoundedRect(
            D2D1::RectF(magRect.right - 34.0f, magRect.top + 6.0f, magRect.right - 6.0f, magRect.top + 24.0f),
            4.0f,
            4.0f);
        m_brush->SetColor(D2D1::ColorF(badgeBg.r, badgeBg.g, badgeBg.b, 0.90f));
        m_renderTarget->FillRoundedRectangle(badgeRect, m_brush.get());
        if (m_badgeTextFormat)
        {
            const std::wstring zoomText = std::to_wstring(zoom) + L"x";
            m_brush->SetColor(textColor);
            m_renderTarget->DrawTextW(
                zoomText.c_str(),
                static_cast<UINT32>(zoomText.size()),
                m_badgeTextFormat.get(),
                badgeRect.rect,
                m_brush.get());
        }

        // Bottom color swatch + formatted string + optional color name
        const float footerTop = magRect.bottom + 10.0f;
        const D2D1_ROUNDED_RECT swatchRect = D2D1::RoundedRect(
            D2D1::RectF(kPaddingDip, footerTop, kPaddingDip + 28.0f, footerTop + 28.0f),
            5.0f,
            5.0f);
        m_brush->SetColor(ToD2DColor(m_currentColor));
        m_renderTarget->FillRoundedRectangle(swatchRect, m_brush.get());
        m_brush->SetColor(borderColor);
        m_renderTarget->DrawRoundedRectangle(swatchRect, m_brush.get(), 1.0f);

        const std::string formatStr = ColorPickerCore::ResolveCopiedFormatString(m_settings);
        const std::wstring valueText = ColorPickerCore::FormatColorW(m_currentColor, formatStr);
        if (m_valueTextFormat)
        {
            const D2D1_RECT_F valueRect = D2D1::RectF(
                kPaddingDip + 36.0f,
                footerTop + 4.0f,
                kCardWidthDip - kPaddingDip,
                footerTop + 28.0f);
            m_brush->SetColor(textColor);
            m_renderTarget->DrawTextW(
                valueText.c_str(),
                static_cast<UINT32>(valueText.size()),
                m_valueTextFormat.get(),
                valueRect,
                m_brush.get(),
                D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }

        if (m_settings.showColorName && m_nameTextFormat)
        {
            const std::string nameNarrow = ColorPickerCore::GetColorName(m_currentColor);
            const std::wstring nameWide(nameNarrow.begin(), nameNarrow.end());
            const D2D1_RECT_F nameRect = D2D1::RectF(
                kPaddingDip + 36.0f,
                footerTop + 26.0f,
                kCardWidthDip - kPaddingDip,
                footerTop + 46.0f);
            m_brush->SetColor(mutedText);
            m_renderTarget->DrawTextW(
                nameWide.c_str(),
                static_cast<UINT32>(nameWide.size()),
                m_nameTextFormat.get(),
                nameRect,
                m_brush.get(),
                D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }

        const HRESULT hr = m_renderTarget->EndDraw();
        if (hr == D2DERR_RECREATE_TARGET)
        {
            ReleaseRenderResources();
        }
    }

    LRESULT CALLBACK PickerOverlay::WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
    {
        PickerOverlay* self = reinterpret_cast<PickerOverlay*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (msg == WM_NCCREATE)
        {
            const auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            self = static_cast<PickerOverlay*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }

        if (self == nullptr)
        {
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }

        switch (msg)
        {
        case WM_PAINT:
        {
            PAINTSTRUCT ps{};
            BeginPaint(hwnd, &ps);
            self->Render();
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_PICKER_MOVE:
            self->HandleCursorMove();
            return 0;
        case WM_PICKER_WHEEL:
            self->HandleWheel(static_cast<int>(wParam));
            return 0;
        case WM_PICKER_CLICK:
            self->HandleClick(static_cast<int>(wParam));
            return 0;
        case WM_PICKER_CANCEL:
            self->Stop();
            return 0;
        case WM_DESTROY:
            self->Stop();
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }
    }

    LRESULT CALLBACK PickerOverlay::MouseHookProc(int nCode, WPARAM wParam, LPARAM lParam)
    {
        if (nCode == HC_ACTION)
        {
            const HWND hwnd = g_overlayHwnd.load();
            if (hwnd != nullptr)
            {
                const auto* info = reinterpret_cast<const MSLLHOOKSTRUCT*>(lParam);
                switch (wParam)
                {
                case WM_MOUSEMOVE:
                    PostMessageW(hwnd, WM_PICKER_MOVE, 0, 0);
                    break;
                case WM_MOUSEWHEEL:
                {
                    const int delta = GET_WHEEL_DELTA_WPARAM(info->mouseData);
                    PostMessageW(hwnd, WM_PICKER_WHEEL, static_cast<WPARAM>(delta), 0);
                    return 1;
                }
                case WM_LBUTTONDOWN:
                    g_swallowUpMask.fetch_or(1 << 0);
                    PostMessageW(hwnd, WM_PICKER_CLICK, 0, 0);
                    return 1;
                case WM_MBUTTONDOWN:
                    g_swallowUpMask.fetch_or(1 << 1);
                    PostMessageW(hwnd, WM_PICKER_CLICK, 1, 0);
                    return 1;
                case WM_RBUTTONDOWN:
                    g_swallowUpMask.fetch_or(1 << 2);
                    PostMessageW(hwnd, WM_PICKER_CLICK, 2, 0);
                    return 1;
                case WM_LBUTTONUP:
                    if (g_swallowUpMask.fetch_and(~(1 << 0)) & (1 << 0))
                    {
                        return 1;
                    }
                    break;
                case WM_MBUTTONUP:
                    if (g_swallowUpMask.fetch_and(~(1 << 1)) & (1 << 1))
                    {
                        return 1;
                    }
                    break;
                case WM_RBUTTONUP:
                    if (g_swallowUpMask.fetch_and(~(1 << 2)) & (1 << 2))
                    {
                        return 1;
                    }
                    break;
                default:
                    break;
                }
            }
        }
        return CallNextHookEx(nullptr, nCode, wParam, lParam);
    }

    LRESULT CALLBACK PickerOverlay::KeyboardHookProc(int nCode, WPARAM wParam, LPARAM lParam)
    {
        if (nCode == HC_ACTION)
        {
            const HWND hwnd = g_overlayHwnd.load();
            if (hwnd != nullptr && (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN))
            {
                const auto* info = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
                if (info->vkCode == VK_ESCAPE)
                {
                    PostMessageW(hwnd, WM_PICKER_CANCEL, 0, 0);
                    return 1;
                }
            }
        }
        return CallNextHookEx(nullptr, nCode, wParam, lParam);
    }
}
