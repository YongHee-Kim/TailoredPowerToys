#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <windowsx.h>
#include <d2d1.h>
#include <dwrite.h>

#include <wil/com.h>
#include <wil/resource.h>

#include <common/interop/shared_constants.h>
#include <common/logger/logger.h>
#include <common/logger/logger_settings.h>
#include <common/SettingsAPI/settings_helpers.h>
#include <common/Themes/windows_colors.h>

#include "PdfRenderEngine.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <format>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace
{
    constexpr wchar_t kWindowClassName[] = L"PowerToysPdfPreviewHandlerWindow";
    constexpr UINT WM_APP_RESIZE = WM_APP + 1;
    constexpr UINT_PTR kParentCheckTimerId = 1;
    constexpr UINT kParentCheckIntervalMs = 500;

    constexpr size_t kMaxCachedPages = 12;
    constexpr float kMinZoom = 0.25f;
    constexpr float kMaxZoom = 4.0f;
    constexpr float kZoomStep = 1.15f;
    constexpr float kPageGapDip = 16.0f;
    constexpr float kPageMarginDip = 20.0f;
    constexpr float kLineScrollDip = 48.0f;

    struct PageLayout
    {
        float top = 0.0f;
        float bottom = 0.0f;
        float width = 0.0f;
        float height = 0.0f;
    };

    struct CachedPageBitmap
    {
        wil::com_ptr_nothrow<ID2D1Bitmap> bitmap;
        uint32_t targetWidth = 0;
        uint32_t targetHeight = 0;
        uint64_t lastUsedTick = 0;
    };

    class PdfPreviewWindow
    {
    public:
        PdfPreviewWindow(HINSTANCE instance, pdf_handlers::PreviewCliArgs args) :
            m_instance(instance),
            m_args(std::move(args))
        {
        }

        ~PdfPreviewWindow()
        {
            StopResizeWatcher();
            DiscardDeviceResources();
        }

        bool Initialize()
        {
            const HRESULT openHr = m_engine.Open(m_args.filePath);
            if (FAILED(openHr))
            {
                Logger::error(L"Failed to open PDF '{}' (HRESULT 0x{:08X})", m_args.filePath, static_cast<uint32_t>(openHr));
            }
            else
            {
                Logger::info(L"Opened PDF '{}' ({} pages)", m_args.filePath, m_engine.Info().pageCount);
            }

            if (FAILED(CreateDeviceIndependentResources()))
            {
                return false;
            }

            WNDCLASSEXW wc{};
            wc.cbSize = sizeof(wc);
            wc.lpfnWndProc = StaticWndProc;
            wc.hInstance = m_instance;
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.lpszClassName = kWindowClassName;
            wc.style = CS_HREDRAW | CS_VREDRAW;

            if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
            {
                Logger::error(L"RegisterClassExW failed: {}", GetLastError());
                return false;
            }

            m_darkMode = WindowsColors::is_dark_mode();

            DWORD style = 0;
            HWND parent = nullptr;
            int x = CW_USEDEFAULT;
            int y = CW_USEDEFAULT;
            int width = 900;
            int height = 1000;
            std::wstring title = L"PDF Preview";

            if (m_args.isEmbedded && m_args.hwndParent && IsWindow(m_args.hwndParent))
            {
                m_embedded = true;
                parent = m_args.hwndParent;
                style = WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_CLIPCHILDREN;
                x = m_args.rect.left;
                y = m_args.rect.top;
                width = std::max(1L, m_args.rect.right - m_args.rect.left);
                height = std::max(1L, m_args.rect.bottom - m_args.rect.top);
            }
            else
            {
                m_embedded = false;
                style = WS_OVERLAPPEDWINDOW | WS_VSCROLL;
                const auto fileName = std::filesystem::path(m_args.filePath).filename().wstring();
                if (!fileName.empty())
                {
                    title = L"PDF Preview - " + fileName;
                }
            }

            m_hwnd = CreateWindowExW(
                0,
                kWindowClassName,
                title.c_str(),
                style,
                x,
                y,
                width,
                height,
                parent,
                nullptr,
                m_instance,
                this);

            if (!m_hwnd)
            {
                Logger::error(L"CreateWindowExW failed: {}", GetLastError());
                return false;
            }

            m_dpi = static_cast<float>(GetDpiForWindow(m_hwnd));
            if (m_dpi <= 0.0f)
            {
                m_dpi = 96.0f;
            }

            RecalculateLayout();
            UpdateScrollBar();

            if (m_embedded)
            {
                SetTimer(m_hwnd, kParentCheckTimerId, kParentCheckIntervalMs, nullptr);
                StartResizeWatcher();
            }

            ShowWindow(m_hwnd, SW_SHOW);
            UpdateWindow(m_hwnd);
            return true;
        }

        int RunMessageLoop()
        {
            MSG msg{};
            while (GetMessageW(&msg, nullptr, 0, 0) > 0)
            {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            return static_cast<int>(msg.wParam);
        }

    private:
        static LRESULT CALLBACK StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
        {
            PdfPreviewWindow* self = nullptr;
            if (msg == WM_NCCREATE)
            {
                const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
                self = static_cast<PdfPreviewWindow*>(cs->lpCreateParams);
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
                self->m_hwnd = hwnd;
            }
            else
            {
                self = reinterpret_cast<PdfPreviewWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            }

            if (self)
            {
                return self->HandleMessage(msg, wParam, lParam);
            }

            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }

        LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam)
        {
            switch (msg)
            {
            case WM_SIZE:
                OnResize(LOWORD(lParam), HIWORD(lParam));
                return 0;

            case WM_DPICHANGED:
                m_dpi = static_cast<float>(HIWORD(wParam));
                if (m_dpi <= 0.0f)
                {
                    m_dpi = 96.0f;
                }
                if (!m_embedded && lParam)
                {
                    const auto* suggested = reinterpret_cast<const RECT*>(lParam);
                    SetWindowPos(
                        m_hwnd,
                        nullptr,
                        suggested->left,
                        suggested->top,
                        suggested->right - suggested->left,
                        suggested->bottom - suggested->top,
                        SWP_NOZORDER | SWP_NOACTIVATE);
                }
                InvalidateCacheAndLayout();
                return 0;

            case WM_PAINT:
            {
                PAINTSTRUCT ps{};
                BeginPaint(m_hwnd, &ps);
                OnPaint();
                EndPaint(m_hwnd, &ps);
                return 0;
            }

            case WM_ERASEBKGND:
                return 1;

            case WM_MOUSEWHEEL:
                OnMouseWheel(GET_WHEEL_DELTA_WPARAM(wParam), GET_KEYSTATE_WPARAM(wParam));
                return 0;

            case WM_VSCROLL:
                OnVScroll(LOWORD(wParam));
                return 0;

            case WM_KEYDOWN:
                OnKeyDown(wParam);
                return 0;

            case WM_SETTINGCHANGE:
            {
                const bool dark = WindowsColors::is_dark_mode();
                if (dark != m_darkMode)
                {
                    m_darkMode = dark;
                    UpdateThemeBrushes();
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
                return 0;
            }

            case WM_APP_RESIZE:
                if (m_embedded && m_args.hwndParent && IsWindow(m_args.hwndParent))
                {
                    RECT rc{};
                    if (GetClientRect(m_args.hwndParent, &rc))
                    {
                        const int w = std::max(1L, rc.right - rc.left);
                        const int h = std::max(1L, rc.bottom - rc.top);
                        SetWindowPos(m_hwnd, nullptr, 0, 0, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
                    }
                }
                return 0;

            case WM_TIMER:
                if (wParam == kParentCheckTimerId && m_embedded)
                {
                    if (!m_args.hwndParent || !IsWindow(m_args.hwndParent))
                    {
                        DestroyWindow(m_hwnd);
                    }
                }
                return 0;

            case WM_LBUTTONDOWN:
                SetFocus(m_hwnd);
                return 0;

            case WM_DESTROY:
                if (m_embedded)
                {
                    KillTimer(m_hwnd, kParentCheckTimerId);
                }
                StopResizeWatcher();
                DiscardDeviceResources();
                PostQuitMessage(0);
                return 0;

            default:
                return DefWindowProcW(m_hwnd, msg, wParam, lParam);
            }
        }

        HRESULT CreateDeviceIndependentResources()
        {
            HRESULT hr = D2D1CreateFactory(
                D2D1_FACTORY_TYPE_SINGLE_THREADED,
                m_d2dFactory.put());
            if (FAILED(hr))
            {
                return hr;
            }

            hr = DWriteCreateFactory(
                DWRITE_FACTORY_TYPE_SHARED,
                __uuidof(IDWriteFactory),
                reinterpret_cast<IUnknown**>(m_dwriteFactory.put()));
            if (FAILED(hr))
            {
                return hr;
            }

            hr = m_dwriteFactory->CreateTextFormat(
                L"Segoe UI",
                nullptr,
                DWRITE_FONT_WEIGHT_SEMI_BOLD,
                DWRITE_FONT_STYLE_NORMAL,
                DWRITE_FONT_STRETCH_NORMAL,
                13.0f,
                L"en-US",
                m_hudFormat.put());
            if (FAILED(hr))
            {
                return hr;
            }

            m_hudFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            m_hudFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

            hr = m_dwriteFactory->CreateTextFormat(
                L"Segoe UI",
                nullptr,
                DWRITE_FONT_WEIGHT_NORMAL,
                DWRITE_FONT_STYLE_NORMAL,
                DWRITE_FONT_STRETCH_NORMAL,
                16.0f,
                L"en-US",
                m_errorFormat.put());
            if (FAILED(hr))
            {
                return hr;
            }

            m_errorFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            m_errorFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            return S_OK;
        }

        HRESULT EnsureDeviceResources()
        {
            if (m_renderTarget)
            {
                return S_OK;
            }

            RECT rc{};
            GetClientRect(m_hwnd, &rc);
            const D2D1_SIZE_U size = D2D1::SizeU(
                static_cast<UINT32>(std::max(1L, rc.right - rc.left)),
                static_cast<UINT32>(std::max(1L, rc.bottom - rc.top)));

            D2D1_RENDER_TARGET_PROPERTIES rtProps = D2D1::RenderTargetProperties();
            rtProps.dpiX = 96.0f;
            rtProps.dpiY = 96.0f;
            rtProps.pixelFormat = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE);

            const HRESULT hr = m_d2dFactory->CreateHwndRenderTarget(
                rtProps,
                D2D1::HwndRenderTargetProperties(m_hwnd, size),
                m_renderTarget.put());
            if (FAILED(hr))
            {
                return hr;
            }

            m_renderTarget->SetDpi(96.0f, 96.0f);
            m_renderTarget->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White), m_paperBrush.put());
            m_renderTarget->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.18f), m_borderBrush.put());
            m_renderTarget->CreateSolidColorBrush(D2D1::ColorF(0.12f, 0.12f, 0.12f, 0.85f), m_hudBgBrush.put());
            m_renderTarget->CreateSolidColorBrush(D2D1::ColorF(0.95f, 0.95f, 0.95f, 1.0f), m_hudTextBrush.put());
            m_renderTarget->CreateSolidColorBrush(D2D1::ColorF(0.85f, 0.85f, 0.85f, 1.0f), m_errorTextBrush.put());
            UpdateThemeBrushes();
            return S_OK;
        }

        void UpdateThemeBrushes()
        {
            if (!m_renderTarget)
            {
                return;
            }

            if (m_darkMode)
            {
                m_borderBrush->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.45f));
                m_hudBgBrush->SetColor(D2D1::ColorF(0.13f, 0.13f, 0.13f, 0.88f));
                m_hudTextBrush->SetColor(D2D1::ColorF(0.94f, 0.94f, 0.94f, 1.0f));
                m_errorTextBrush->SetColor(D2D1::ColorF(0.86f, 0.86f, 0.86f, 1.0f));
            }
            else
            {
                m_borderBrush->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.18f));
                m_hudBgBrush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.90f));
                m_hudTextBrush->SetColor(D2D1::ColorF(0.12f, 0.12f, 0.12f, 1.0f));
                m_errorTextBrush->SetColor(D2D1::ColorF(0.20f, 0.20f, 0.20f, 1.0f));
            }
        }

        void DiscardDeviceResources()
        {
            m_pageCache.clear();
            m_paperBrush.reset();
            m_borderBrush.reset();
            m_hudBgBrush.reset();
            m_hudTextBrush.reset();
            m_errorTextBrush.reset();
            m_renderTarget.reset();
        }

        float DpiScale() const noexcept
        {
            return m_dpi / 96.0f;
        }

        void OnResize(UINT width, UINT height)
        {
            if (m_renderTarget)
            {
                const HRESULT hr = m_renderTarget->Resize(D2D1::SizeU(std::max(1U, width), std::max(1U, height)));
                if (hr == D2DERR_RECREATE_TARGET)
                {
                    DiscardDeviceResources();
                }
            }

            const float oldFitWidth = m_cachedFitWidth;
            RecalculateLayout();
            if (std::fabs(m_cachedFitWidth - oldFitWidth) > 2.0f)
            {
                m_pageCache.clear();
            }

            ClampScroll();
            UpdateScrollBar();
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }

        void InvalidateCacheAndLayout()
        {
            m_pageCache.clear();
            RecalculateLayout();
            ClampScroll();
            UpdateScrollBar();
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }

        void RecalculateLayout()
        {
            m_pageLayouts.clear();
            m_totalDocHeight = 0.0f;

            if (!m_hwnd || !m_engine.IsOpen())
            {
                return;
            }

            RECT rc{};
            GetClientRect(m_hwnd, &rc);
            const float clientW = static_cast<float>(std::max(1L, rc.right - rc.left));
            const float scale = DpiScale();
            const float margin = kPageMarginDip * scale;
            const float gap = kPageGapDip * scale;

            const auto& info = m_engine.Info();
            double maxPageWidth = 1.0;
            for (const auto& sz : info.pageSizes)
            {
                if (sz.width > maxPageWidth)
                {
                    maxPageWidth = sz.width;
                }
            }

            const float availableW = std::max(64.0f, clientW - 2.0f * margin);
            const float fitWidth = std::min(availableW, static_cast<float>(pdf_handlers::kMaxRenderDim) / m_zoom);
            m_cachedFitWidth = availableW;

            const float baseScale = fitWidth / static_cast<float>(maxPageWidth);
            const float effectiveScale = baseScale * m_zoom;

            float y = margin;
            m_pageLayouts.reserve(info.pageCount);
            for (const auto& sz : info.pageSizes)
            {
                const float safeW = static_cast<float>(std::max(1.0, sz.width));
                const float safeH = static_cast<float>(std::max(1.0, sz.height));
                const float pageW = std::clamp(safeW * effectiveScale, 16.0f, static_cast<float>(pdf_handlers::kMaxRenderDim));
                const float pageH = std::clamp(safeH * effectiveScale, 16.0f, static_cast<float>(pdf_handlers::kMaxRenderDim));

                m_pageLayouts.push_back({ y, y + pageH, pageW, pageH });
                y += pageH + gap;
            }

            if (!m_pageLayouts.empty())
            {
                y -= gap;
            }
            m_totalDocHeight = y + margin;
        }

        float MaxScrollY() const noexcept
        {
            if (!m_hwnd)
            {
                return 0.0f;
            }
            RECT rc{};
            GetClientRect(m_hwnd, &rc);
            const float clientH = static_cast<float>(std::max(0L, rc.bottom - rc.top));
            return std::max(0.0f, m_totalDocHeight - clientH);
        }

        void ClampScroll() noexcept
        {
            m_scrollY = std::clamp(m_scrollY, 0.0f, MaxScrollY());
        }

        void UpdateScrollBar()
        {
            if (!m_hwnd)
            {
                return;
            }

            RECT rc{};
            GetClientRect(m_hwnd, &rc);
            const int clientH = std::max(1L, rc.bottom - rc.top);
            const int docH = std::max(clientH, static_cast<int>(std::ceil(m_totalDocHeight)));

            SCROLLINFO si{};
            si.cbSize = sizeof(si);
            si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
            si.nMin = 0;
            si.nMax = docH - 1;
            si.nPage = static_cast<UINT>(clientH);
            si.nPos = static_cast<int>(std::lround(m_scrollY));
            SetScrollInfo(m_hwnd, SB_VERT, &si, TRUE);
        }

        void ScrollBy(float deltaY)
        {
            const float prev = m_scrollY;
            m_scrollY = std::clamp(m_scrollY + deltaY, 0.0f, MaxScrollY());
            if (std::fabs(m_scrollY - prev) > 0.01f)
            {
                UpdateScrollBar();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
        }

        void SetZoom(float newZoom)
        {
            const float clamped = std::clamp(newZoom, kMinZoom, kMaxZoom);
            if (std::fabs(clamped - m_zoom) < 0.001f)
            {
                return;
            }

            const float oldHeight = std::max(1.0f, m_totalDocHeight);
            RECT rc{};
            GetClientRect(m_hwnd, &rc);
            const float clientH = static_cast<float>(std::max(1L, rc.bottom - rc.top));
            const float anchorFraction = (m_scrollY + clientH * 0.5f) / oldHeight;

            m_zoom = clamped;
            m_pageCache.clear();
            RecalculateLayout();

            m_scrollY = anchorFraction * m_totalDocHeight - clientH * 0.5f;
            ClampScroll();
            UpdateScrollBar();
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }

        void OnMouseWheel(int delta, UINT keyState)
        {
            if (keyState & MK_CONTROL)
            {
                if (delta > 0)
                {
                    SetZoom(m_zoom * kZoomStep);
                }
                else if (delta < 0)
                {
                    SetZoom(m_zoom / kZoomStep);
                }
                return;
            }

            UINT wheelLines = 3;
            SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &wheelLines, 0);
            if (wheelLines == WHEEL_PAGESCROLL)
            {
                RECT rc{};
                GetClientRect(m_hwnd, &rc);
                const float pageH = static_cast<float>(std::max(1L, rc.bottom - rc.top));
                ScrollBy(-static_cast<float>(delta) / static_cast<float>(WHEEL_DELTA) * pageH);
            }
            else
            {
                const float step = static_cast<float>(wheelLines) * kLineScrollDip * DpiScale() * 0.5f;
                ScrollBy(-static_cast<float>(delta) / static_cast<float>(WHEEL_DELTA) * step);
            }
        }

        void OnVScroll(UINT code)
        {
            RECT rc{};
            GetClientRect(m_hwnd, &rc);
            const float pageH = static_cast<float>(std::max(1L, rc.bottom - rc.top));
            const float lineStep = kLineScrollDip * DpiScale();

            switch (code)
            {
            case SB_LINEUP:
                ScrollBy(-lineStep);
                break;
            case SB_LINEDOWN:
                ScrollBy(lineStep);
                break;
            case SB_PAGEUP:
                ScrollBy(-pageH * 0.9f);
                break;
            case SB_PAGEDOWN:
                ScrollBy(pageH * 0.9f);
                break;
            case SB_TOP:
                ScrollBy(-m_scrollY);
                break;
            case SB_BOTTOM:
                ScrollBy(MaxScrollY() - m_scrollY);
                break;
            case SB_THUMBTRACK:
            case SB_THUMBPOSITION:
            {
                SCROLLINFO si{};
                si.cbSize = sizeof(si);
                si.fMask = SIF_TRACKPOS;
                if (GetScrollInfo(m_hwnd, SB_VERT, &si))
                {
                    ScrollBy(static_cast<float>(si.nTrackPos) - m_scrollY);
                }
                break;
            }
            default:
                break;
            }
        }

        void OnKeyDown(WPARAM vk)
        {
            RECT rc{};
            GetClientRect(m_hwnd, &rc);
            const float pageH = static_cast<float>(std::max(1L, rc.bottom - rc.top));
            const float lineStep = kLineScrollDip * DpiScale();

            switch (vk)
            {
            case VK_UP:
                ScrollBy(-lineStep);
                break;
            case VK_DOWN:
                ScrollBy(lineStep);
                break;
            case VK_PRIOR:
                ScrollBy(-pageH * 0.9f);
                break;
            case VK_NEXT:
                ScrollBy(pageH * 0.9f);
                break;
            case VK_HOME:
                ScrollBy(-m_scrollY);
                break;
            case VK_END:
                ScrollBy(MaxScrollY() - m_scrollY);
                break;
            case VK_OEM_PLUS:
            case VK_ADD:
                SetZoom(m_zoom * kZoomStep);
                break;
            case VK_OEM_MINUS:
            case VK_SUBTRACT:
                SetZoom(m_zoom / kZoomStep);
                break;
            case '0':
            case VK_NUMPAD0:
                SetZoom(1.0f);
                break;
            default:
                break;
            }
        }

        ID2D1Bitmap* GetOrRenderPageBitmap(uint32_t pageIndex, uint32_t targetW, uint32_t targetH)
        {
            if (!m_renderTarget)
            {
                return nullptr;
            }

            ++m_lruTick;

            const auto it = m_pageCache.find(pageIndex);
            if (it != m_pageCache.end() &&
                it->second.bitmap &&
                it->second.targetWidth == targetW &&
                it->second.targetHeight == targetH)
            {
                it->second.lastUsedTick = m_lruTick;
                return it->second.bitmap.get();
            }

            std::vector<uint8_t> pixels;
            uint32_t stride = 0;
            uint32_t outW = 0;
            uint32_t outH = 0;
            const HRESULT hr = m_engine.RenderPageToBgra(pageIndex, targetW, targetH, pixels, stride, outW, outH);
            if (FAILED(hr) || pixels.empty() || outW == 0 || outH == 0)
            {
                Logger::warn(L"Failed to render PDF page {} (HRESULT 0x{:08X})", pageIndex, static_cast<uint32_t>(hr));
                return nullptr;
            }

            if (it == m_pageCache.end() && m_pageCache.size() >= kMaxCachedPages)
            {
                auto evictIt = m_pageCache.begin();
                for (auto cur = std::next(m_pageCache.begin()); cur != m_pageCache.end(); ++cur)
                {
                    if (cur->second.lastUsedTick < evictIt->second.lastUsedTick)
                    {
                        evictIt = cur;
                    }
                }
                m_pageCache.erase(evictIt);
            }

            D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
                96.0f,
                96.0f);

            wil::com_ptr_nothrow<ID2D1Bitmap> bitmap;
            const HRESULT bmpHr = m_renderTarget->CreateBitmap(
                D2D1::SizeU(outW, outH),
                pixels.data(),
                stride,
                props,
                bitmap.put());
            if (FAILED(bmpHr))
            {
                return nullptr;
            }

            CachedPageBitmap entry;
            entry.bitmap = std::move(bitmap);
            entry.targetWidth = targetW;
            entry.targetHeight = targetH;
            entry.lastUsedTick = m_lruTick;

            auto* raw = entry.bitmap.get();
            m_pageCache[pageIndex] = std::move(entry);
            return raw;
        }

        uint32_t CurrentPageNumber(float viewTop, float viewBottom) const noexcept
        {
            if (m_pageLayouts.empty())
            {
                return 0;
            }

            const float mid = (viewTop + viewBottom) * 0.5f;
            for (uint32_t i = 0; i < static_cast<uint32_t>(m_pageLayouts.size()); ++i)
            {
                if (mid <= m_pageLayouts[i].bottom)
                {
                    return i + 1;
                }
            }
            return static_cast<uint32_t>(m_pageLayouts.size());
        }

        void DrawHud(float clientW, float clientH, uint32_t currentPage, uint32_t pageCount)
        {
            if (!m_hudFormat || pageCount == 0)
            {
                return;
            }

            const float scale = DpiScale();
            std::wstring label;
            if (std::fabs(m_zoom - 1.0f) > 0.01f)
            {
                label = std::format(L"Page {} / {}  ({}%)", currentPage, pageCount, static_cast<int>(std::lround(m_zoom * 100.0f)));
            }
            else
            {
                label = std::format(L"Page {} / {}", currentPage, pageCount);
            }

            const float pillH = 30.0f * scale;
            const float minPillW = (std::fabs(m_zoom - 1.0f) > 0.01f) ? 156.0f * scale : 104.0f * scale;
            const float pad = 16.0f * scale;
            const D2D1_RECT_F pillRect = D2D1::RectF(
                std::max(pad, clientW - pad - minPillW),
                std::max(pad, clientH - pad - pillH),
                std::max(pad + 1.0f, clientW - pad),
                std::max(pad + 1.0f, clientH - pad));

            const float radius = 6.0f * scale;
            m_renderTarget->FillRoundedRectangle(D2D1::RoundedRect(pillRect, radius, radius), m_hudBgBrush.get());
            m_renderTarget->DrawRoundedRectangle(D2D1::RoundedRect(pillRect, radius, radius), m_borderBrush.get(), 1.0f);
            m_renderTarget->DrawTextW(
                label.c_str(),
                static_cast<UINT32>(label.size()),
                m_hudFormat.get(),
                pillRect,
                m_hudTextBrush.get());
        }

        void OnPaint()
        {
            if (FAILED(EnsureDeviceResources()))
            {
                return;
            }

            RECT rc{};
            GetClientRect(m_hwnd, &rc);
            const float clientW = static_cast<float>(std::max(1L, rc.right - rc.left));
            const float clientH = static_cast<float>(std::max(1L, rc.bottom - rc.top));

            const D2D1_COLOR_F backdrop = m_darkMode
                ? D2D1::ColorF(0x1E / 255.0f, 0x1E / 255.0f, 0x1E / 255.0f, 1.0f)
                : D2D1::ColorF(0xF3 / 255.0f, 0xF3 / 255.0f, 0xF3 / 255.0f, 1.0f);

            m_renderTarget->BeginDraw();
            m_renderTarget->Clear(backdrop);

            if (!m_engine.IsOpen() || m_pageLayouts.empty())
            {
                if (m_errorFormat)
                {
                    constexpr wchar_t kErrorMsg[] = L"Unable to preview PDF document.";
                    m_renderTarget->DrawTextW(
                        kErrorMsg,
                        static_cast<UINT32>(std::wcslen(kErrorMsg)),
                        m_errorFormat.get(),
                        D2D1::RectF(0.0f, 0.0f, clientW, clientH),
                        m_errorTextBrush.get());
                }
            }
            else
            {
                const float viewTop = m_scrollY;
                const float viewBottom = m_scrollY + clientH;
                const uint32_t pageCount = static_cast<uint32_t>(m_pageLayouts.size());

                uint32_t firstVisible = pageCount;
                uint32_t lastVisible = 0;

                for (uint32_t i = 0; i < pageCount; ++i)
                {
                    const auto& layout = m_pageLayouts[i];
                    if (layout.bottom >= viewTop && layout.top <= viewBottom)
                    {
                        if (firstVisible == pageCount)
                        {
                            firstVisible = i;
                        }
                        lastVisible = i;
                    }
                }

                if (firstVisible < pageCount)
                {
                    const float margin = kPageMarginDip * DpiScale();
                    for (uint32_t i = firstVisible; i <= lastVisible; ++i)
                    {
                        const auto& layout = m_pageLayouts[i];
                        const float x = (layout.width < clientW) ? (clientW - layout.width) * 0.5f : margin;
                        const float y = layout.top - m_scrollY;
                        const D2D1_RECT_F destRect = D2D1::RectF(x, y, x + layout.width, y + layout.height);

                        const auto targetW = static_cast<uint32_t>(std::clamp(std::lround(layout.width), 16L, static_cast<long>(pdf_handlers::kMaxRenderDim)));
                        const auto targetH = static_cast<uint32_t>(std::clamp(std::lround(layout.height), 16L, static_cast<long>(pdf_handlers::kMaxRenderDim)));

                        m_renderTarget->FillRectangle(destRect, m_paperBrush.get());
                        if (ID2D1Bitmap* bmp = GetOrRenderPageBitmap(i, targetW, targetH))
                        {
                            m_renderTarget->DrawBitmap(bmp, destRect);
                        }
                        m_renderTarget->DrawRectangle(destRect, m_borderBrush.get(), 1.0f);
                    }

                    // Pre-warm 1 neighbor page above and 1 below the visible range.
                    if (firstVisible > 0)
                    {
                        const uint32_t prev = firstVisible - 1;
                        const auto& layout = m_pageLayouts[prev];
                        const auto targetW = static_cast<uint32_t>(std::clamp(std::lround(layout.width), 16L, static_cast<long>(pdf_handlers::kMaxRenderDim)));
                        const auto targetH = static_cast<uint32_t>(std::clamp(std::lround(layout.height), 16L, static_cast<long>(pdf_handlers::kMaxRenderDim)));
                        (void)GetOrRenderPageBitmap(prev, targetW, targetH);
                    }
                    if (lastVisible + 1 < pageCount)
                    {
                        const uint32_t next = lastVisible + 1;
                        const auto& layout = m_pageLayouts[next];
                        const auto targetW = static_cast<uint32_t>(std::clamp(std::lround(layout.width), 16L, static_cast<long>(pdf_handlers::kMaxRenderDim)));
                        const auto targetH = static_cast<uint32_t>(std::clamp(std::lround(layout.height), 16L, static_cast<long>(pdf_handlers::kMaxRenderDim)));
                        (void)GetOrRenderPageBitmap(next, targetW, targetH);
                    }
                }

                const uint32_t currentPage = CurrentPageNumber(viewTop, viewBottom);
                DrawHud(clientW, clientH, currentPage, pageCount);
            }

            const HRESULT endHr = m_renderTarget->EndDraw();
            if (endHr == D2DERR_RECREATE_TARGET)
            {
                DiscardDeviceResources();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
        }

        void StartResizeWatcher()
        {
            if (m_resizeThread.joinable())
            {
                return;
            }

            m_stopEvent.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
            m_resizeEvent.reset(CreateEventW(nullptr, FALSE, FALSE, CommonSharedConstants::PDF_PREVIEW_RESIZE_EVENT));
            if (!m_stopEvent || !m_resizeEvent)
            {
                Logger::warn(L"Failed to create resize watcher events: {}", GetLastError());
                return;
            }

            const HWND hwnd = m_hwnd;
            const HANDLE stopEvent = m_stopEvent.get();
            const HANDLE resizeEvent = m_resizeEvent.get();
            m_resizeThread = std::thread([hwnd, stopEvent, resizeEvent]() {
                HANDLE handles[2] = { stopEvent, resizeEvent };
                while (true)
                {
                    const DWORD waitResult = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
                    if (waitResult == WAIT_OBJECT_0 + 1)
                    {
                        if (IsWindow(hwnd))
                        {
                            PostMessageW(hwnd, WM_APP_RESIZE, 0, 0);
                        }
                    }
                    else
                    {
                        break;
                    }
                }
            });
        }

        void StopResizeWatcher()
        {
            if (m_stopEvent)
            {
                SetEvent(m_stopEvent.get());
            }
            if (m_resizeThread.joinable())
            {
                m_resizeThread.join();
            }
            m_resizeEvent.reset();
            m_stopEvent.reset();
        }

        HINSTANCE m_instance = nullptr;
        pdf_handlers::PreviewCliArgs m_args;
        HWND m_hwnd = nullptr;
        bool m_embedded = false;
        bool m_darkMode = false;
        float m_dpi = 96.0f;
        float m_zoom = 1.0f;
        float m_scrollY = 0.0f;
        float m_totalDocHeight = 0.0f;
        float m_cachedFitWidth = 0.0f;
        uint64_t m_lruTick = 0;

        pdf_handlers::PdfRenderEngine m_engine;
        std::vector<PageLayout> m_pageLayouts;
        std::unordered_map<uint32_t, CachedPageBitmap> m_pageCache;

        wil::com_ptr_nothrow<ID2D1Factory> m_d2dFactory;
        wil::com_ptr_nothrow<IDWriteFactory> m_dwriteFactory;
        wil::com_ptr_nothrow<IDWriteTextFormat> m_hudFormat;
        wil::com_ptr_nothrow<IDWriteTextFormat> m_errorFormat;
        wil::com_ptr_nothrow<ID2D1HwndRenderTarget> m_renderTarget;
        wil::com_ptr_nothrow<ID2D1SolidColorBrush> m_paperBrush;
        wil::com_ptr_nothrow<ID2D1SolidColorBrush> m_borderBrush;
        wil::com_ptr_nothrow<ID2D1SolidColorBrush> m_hudBgBrush;
        wil::com_ptr_nothrow<ID2D1SolidColorBrush> m_hudTextBrush;
        wil::com_ptr_nothrow<ID2D1SolidColorBrush> m_errorTextBrush;

        wil::unique_handle m_stopEvent;
        wil::unique_handle m_resizeEvent;
        std::thread m_resizeThread;
    };
}

int APIENTRY wWinMain(HINSTANCE hInstance, HINSTANCE /*hPrevInstance*/, LPWSTR lpCmdLine, int /*nCmdShow*/)
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    pdf_handlers::MtaApartmentScope apartment;

    std::filesystem::path logFilePath(PTSettingsHelper::get_local_low_folder_location());
    logFilePath.append(LogSettings::pdfPrevLogPath);
    Logger::init(LogSettings::pdfPrevLoggerName, logFilePath.wstring(), PTSettingsHelper::get_log_settings_file_location());

    const auto args = pdf_handlers::ParsePreviewCliArgs(lpCmdLine ? lpCmdLine : L"");
    if (!args.valid)
    {
        Logger::error(L"Invalid command line arguments for PdfPreviewHandler.");
        return 1;
    }

    PdfPreviewWindow window(hInstance, args);
    if (!window.Initialize())
    {
        return 1;
    }

    return window.RunMessageLoop();
}
