#include "pch.h"

#include "SvgRenderEngine.h"
#include "SvgSettings.h"

#include <common/Display/dpi_aware.h>
#include <common/SettingsAPI/settings_helpers.h>
#include <common/Themes/windows_colors.h>
#include <common/interop/shared_constants.h>
#include <common/logger/logger.h>
#include <common/logger/logger_settings.h>

#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace
{
    constexpr wchar_t kWindowClassName[] = L"PowerToys_SvgPreviewHandler_Window";
    constexpr UINT_PTR kParentWatchTimerId = 1;
    constexpr UINT kParentWatchIntervalMs = 250;
    constexpr size_t kMaxSvgFileBytes = 64u * 1024u * 1024u;
    constexpr float kMinZoom = 0.1f;
    constexpr float kMaxZoom = 32.0f;
    constexpr float kZoomStep = 1.15f;
    constexpr float kCheckerSizeDip = 12.0f;

    struct CommandLineArgs
    {
        std::wstring filePath;
        HWND hwndParent{ nullptr };
        RECT parentRect{ 0, 0, 800, 600 };
        bool embedded{ false };
    };

    struct LocalFreeDeleter
    {
        void operator()(wchar_t** ptr) const noexcept
        {
            if (ptr != nullptr)
            {
                LocalFree(ptr);
            }
        }
    };

    bool ParseHwndHex(const wchar_t* text, HWND& outHwnd) noexcept
    {
        outHwnd = nullptr;
        if (text == nullptr || *text == L'\0')
        {
            return false;
        }
        errno = 0;
        wchar_t* end = nullptr;
        const unsigned long long val = std::wcstoull(text, &end, 16);
        if (errno != 0 || end == text || *end != L'\0')
        {
            return false;
        }
        const uintptr_t addr = static_cast<uintptr_t>(val);
        outHwnd = static_cast<HWND>(std::bit_cast<void*>(addr));
        return true;
    }

    bool ParseLongArg(const wchar_t* text, LONG& outVal) noexcept
    {
        if (text == nullptr || *text == L'\0')
        {
            return false;
        }
        errno = 0;
        wchar_t* end = nullptr;
        const long val = std::wcstol(text, &end, 10);
        if (errno != 0 || end == text || *end != L'\0')
        {
            return false;
        }
        outVal = static_cast<LONG>(val);
        return true;
    }

    bool ParseCommandLine(CommandLineArgs& outArgs)
    {
        int argc = 0;
        const std::unique_ptr<wchar_t*, LocalFreeDeleter> argv(CommandLineToArgvW(GetCommandLineW(), &argc));
        if (!argv || argc < 2)
        {
            return false;
        }

        const auto args = std::span<wchar_t*>(argv.get(), static_cast<size_t>(argc));
        outArgs.filePath = args[1];
        if (outArgs.filePath.empty())
        {
            return false;
        }

        if (argc >= 7)
        {
            HWND parent = nullptr;
            if (!ParseHwndHex(args[2], parent))
            {
                return false;
            }
            LONG left = 0;
            LONG right = 0;
            LONG top = 0;
            LONG bottom = 0;
            if (!ParseLongArg(args[3], left) ||
                !ParseLongArg(args[4], right) ||
                !ParseLongArg(args[5], top) ||
                !ParseLongArg(args[6], bottom))
            {
                return false;
            }
            if (parent != nullptr)
            {
                outArgs.hwndParent = parent;
                outArgs.parentRect = { left, top, right, bottom };
                outArgs.embedded = true;
            }
        }
        return true;
    }

    bool ReadFileBytes(const std::filesystem::path& path, std::vector<uint8_t>& outBytes, std::wstring& outError)
    {
        outBytes.clear();
        outError.clear();

        std::error_code ec;
        const auto size = std::filesystem::file_size(path, ec);
        if (ec)
        {
            outError = L"Unable to access SVG file.";
            return false;
        }
        if (size == 0)
        {
            outError = L"SVG file is empty.";
            return false;
        }
        if (size > kMaxSvgFileBytes)
        {
            outError = L"SVG file exceeds the maximum supported size.";
            return false;
        }

        std::ifstream file(path, std::ios::binary);
        if (!file.is_open())
        {
            outError = L"Unable to open SVG file.";
            return false;
        }

        outBytes.resize(static_cast<size_t>(size));
        std::vector<char> buffer(static_cast<size_t>(size));
        file.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const size_t readCount = static_cast<size_t>(file.gcount());
        outBytes.resize(readCount);
        for (size_t i = 0; i < readCount; ++i)
        {
            outBytes[i] = static_cast<uint8_t>(buffer[i]);
        }
        if (outBytes.empty())
        {
            outError = L"SVG file is empty.";
            return false;
        }
        return true;
    }

    D2D1_COLOR_F ColorFromRgb(uint32_t rgb) noexcept
    {
        const float r = static_cast<float>((rgb >> 16) & 0xFFu) / 255.0f;
        const float g = static_cast<float>((rgb >> 8) & 0xFFu) / 255.0f;
        const float b = static_cast<float>(rgb & 0xFFu) / 255.0f;
        return D2D1::ColorF(r, g, b, 1.0f);
    }

    class SvgPreviewWindow
    {
    public:
        explicit SvgPreviewWindow(CommandLineArgs args) :
            m_args(std::move(args))
        {
        }

        ~SvgPreviewWindow() noexcept
        {
            ReleaseRenderResources();
            if (m_resizeEvent != nullptr)
            {
                CloseHandle(m_resizeEvent);
                m_resizeEvent = nullptr;
            }
        }

        SvgPreviewWindow(const SvgPreviewWindow&) = delete;
        SvgPreviewWindow& operator=(const SvgPreviewWindow&) = delete;
        SvgPreviewWindow(SvgPreviewWindow&&) = delete;
        SvgPreviewWindow& operator=(SvgPreviewWindow&&) = delete;

        int Run(HINSTANCE hInstance, int nCmdShow)
        {
            if (m_args.embedded && !IsWindow(m_args.hwndParent))
            {
                return 0;
            }

            m_settings = LoadSvgSettingsFromFile(GetDefaultSvgSettingsPath());
            m_isDarkMode = WindowsColors::is_dark_mode();

            if (!ReadFileBytes(m_args.filePath, m_svgBytes, m_errorMessage))
            {
                Logger::error(L"Failed to read SVG file '{}': {}", m_args.filePath, m_errorMessage);
            }

            WNDCLASSEXW wc{};
            wc.cbSize = sizeof(wc);
            wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
            wc.lpfnWndProc = StaticWndProc;
            wc.hInstance = hInstance;
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.lpszClassName = kWindowClassName;
            RegisterClassExW(&wc);

            const DWORD style = m_args.embedded ? (WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN) : WS_OVERLAPPEDWINDOW;
            const int x = m_args.embedded ? m_args.parentRect.left : CW_USEDEFAULT;
            const int y = m_args.embedded ? m_args.parentRect.top : CW_USEDEFAULT;
            const int w = m_args.embedded ? std::max<int>(1, m_args.parentRect.right - m_args.parentRect.left) : 960;
            const int h = m_args.embedded ? std::max<int>(1, m_args.parentRect.bottom - m_args.parentRect.top) : 720;

            const std::wstring title = m_args.embedded ? L"PowerToys SVG Preview" : (std::filesystem::path(m_args.filePath).filename().wstring() + L" - SVG Preview");
            m_hwnd = CreateWindowExW(
                0,
                kWindowClassName,
                title.c_str(),
                style,
                x,
                y,
                w,
                h,
                m_args.hwndParent,
                nullptr,
                hInstance,
                this);
            if (m_hwnd == nullptr)
            {
                Logger::error(L"CreateWindowExW failed for SVG preview window. Error: {}", GetLastError());
                return 1;
            }

            if (m_args.embedded)
            {
                m_resizeEvent = CreateEventW(nullptr, FALSE, FALSE, CommonSharedConstants::SVG_PREVIEW_RESIZE_EVENT);
                SetTimer(m_hwnd, kParentWatchTimerId, kParentWatchIntervalMs, nullptr);
            }

            ShowWindow(m_hwnd, m_args.embedded ? SW_SHOW : nCmdShow);
            UpdateWindow(m_hwnd);

            return RunMessageLoop();
        }

    private:
        CommandLineArgs m_args;
        HWND m_hwnd{ nullptr };
        HANDLE m_resizeEvent{ nullptr };
        SvgSettings m_settings{};
        bool m_isDarkMode{ false };

        std::vector<uint8_t> m_svgBytes;
        std::wstring m_errorMessage;

        SvgD2DContext m_d2d;
        ComPtr<IDXGISwapChain1> m_swapChain;
        ComPtr<ID2D1Bitmap1> m_targetBitmap;
        ComPtr<ID2D1SvgDocument> m_svgDoc;
        SvgDimensions m_naturalSize{ 512.0f, 512.0f };
        bool m_svgAttempted{ false };
        UINT m_dpi{ 96 };

        float m_zoom{ 1.0f };
        float m_panX{ 0.0f };
        float m_panY{ 0.0f };
        bool m_dragging{ false };
        POINT m_lastDragPt{ 0, 0 };

        void ReleaseRenderResources() noexcept
        {
            if (m_d2d.IsInitialized())
            {
                m_d2d.GetD2DDeviceContext()->SetTarget(nullptr);
            }
            m_svgDoc.Reset();
            m_targetBitmap.Reset();
            m_swapChain.Reset();
            m_d2d.Reset();
            m_svgAttempted = false;
        }

        HRESULT EnsureDeviceAndSvg()
        {
            if (!m_d2d.IsInitialized())
            {
                const HRESULT hr = m_d2d.Initialize();
                if (FAILED(hr))
                {
                    m_errorMessage = L"Failed to initialize Direct2D 1.3 renderer.";
                    return hr;
                }
            }

            if (!m_svgAttempted && m_errorMessage.empty() && !m_svgBytes.empty())
            {
                m_svgAttempted = true;
                std::wstring err;
                const HRESULT hr = CreateSvgDocumentFromBytes(
                    m_d2d.GetD2DDeviceContext(),
                    m_svgBytes,
                    m_naturalSize,
                    m_svgDoc,
                    err);
                if (FAILED(hr))
                {
                    m_errorMessage = err.empty() ? L"Invalid SVG document." : err;
                    Logger::error(L"Failed to create SVG document: {} (hr={:#x})", m_errorMessage, static_cast<unsigned long>(hr));
                }
            }

            if (!m_swapChain)
            {
                RECT rc{};
                GetClientRect(m_hwnd, &rc);
                const UINT width = static_cast<UINT>(std::max<LONG>(1, rc.right - rc.left));
                const UINT height = static_cast<UINT>(std::max<LONG>(1, rc.bottom - rc.top));

                ComPtr<IDXGIDevice> dxgiDevice;
                HRESULT hr = m_d2d.GetD3DDevice()->QueryInterface(IID_PPV_ARGS(&dxgiDevice));
                if (FAILED(hr))
                {
                    return hr;
                }
                ComPtr<IDXGIAdapter> adapter;
                hr = dxgiDevice->GetAdapter(&adapter);
                if (FAILED(hr))
                {
                    return hr;
                }
                ComPtr<IDXGIFactory2> factory;
                hr = adapter->GetParent(IID_PPV_ARGS(&factory));
                if (FAILED(hr))
                {
                    return hr;
                }

                DXGI_SWAP_CHAIN_DESC1 desc{};
                desc.Width = width;
                desc.Height = height;
                desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
                desc.SampleDesc.Count = 1;
                desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
                desc.BufferCount = 2;
                desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
                desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;

                hr = factory->CreateSwapChainForHwnd(
                    m_d2d.GetD3DDevice(),
                    m_hwnd,
                    &desc,
                    nullptr,
                    nullptr,
                    &m_swapChain);
                if (FAILED(hr))
                {
                    return hr;
                }

                hr = RecreateTargetBitmap();
                if (FAILED(hr))
                {
                    return hr;
                }
            }

            return S_OK;
        }

        HRESULT RecreateTargetBitmap() noexcept
        {
            if (!m_swapChain || !m_d2d.IsInitialized())
            {
                return E_UNEXPECTED;
            }
            ID2D1DeviceContext5* ctx = m_d2d.GetD2DDeviceContext();
            ctx->SetTarget(nullptr);
            m_targetBitmap.Reset();

            ComPtr<IDXGISurface> surface;
            HRESULT hr = m_swapChain->GetBuffer(0, IID_PPV_ARGS(&surface));
            if (FAILED(hr))
            {
                return hr;
            }

            DPIAware::GetScreenDPIForWindow(m_hwnd, m_dpi);
            if (m_dpi == 0)
            {
                m_dpi = 96;
            }

            D2D1_BITMAP_PROPERTIES1 props{};
            props.pixelFormat.format = DXGI_FORMAT_B8G8R8A8_UNORM;
            props.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
            props.dpiX = static_cast<float>(m_dpi);
            props.dpiY = static_cast<float>(m_dpi);
            props.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW;

            hr = ctx->CreateBitmapFromDxgiSurface(surface.Get(), &props, &m_targetBitmap);
            if (FAILED(hr))
            {
                return hr;
            }

            ctx->SetDpi(static_cast<float>(m_dpi), static_cast<float>(m_dpi));
            return S_OK;
        }

        void ResizeSwapChain() noexcept
        {
            if (!m_swapChain || !m_d2d.IsInitialized())
            {
                return;
            }
            RECT rc{};
            GetClientRect(m_hwnd, &rc);
            const UINT width = static_cast<UINT>(std::max<LONG>(0, rc.right - rc.left));
            const UINT height = static_cast<UINT>(std::max<LONG>(0, rc.bottom - rc.top));
            if (width == 0 || height == 0)
            {
                return;
            }

            ID2D1DeviceContext5* ctx = m_d2d.GetD2DDeviceContext();
            ctx->SetTarget(nullptr);
            m_targetBitmap.Reset();

            const HRESULT hr = m_swapChain->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0);
            if (FAILED(hr))
            {
                ReleaseRenderResources();
                return;
            }
            if (FAILED(RecreateTargetBitmap()))
            {
                ReleaseRenderResources();
            }
        }

        void DrawBackground(ID2D1DeviceContext5* ctx, float widthDip, float heightDip) const noexcept
        {
            if (m_settings.backgroundMode == SvgBackgroundMode::Solid)
            {
                ctx->Clear(ColorFromRgb(m_settings.solidColorRgb));
                return;
            }

            if (m_settings.backgroundMode == SvgBackgroundMode::Checkered)
            {
                const bool dark = (m_settings.checkeredShade == SvgCheckeredShade::Dark);
                const D2D1_COLOR_F colorA = dark ? ColorFromRgb(0x2B2B2Bu) : ColorFromRgb(0xFFFFFFu);
                const D2D1_COLOR_F colorB = dark ? ColorFromRgb(0x3C3C3Cu) : ColorFromRgb(0xE0E0E0u);
                ctx->Clear(colorA);

                ComPtr<ID2D1SolidColorBrush> tileBrush;
                if (SUCCEEDED(ctx->CreateSolidColorBrush(colorB, &tileBrush)))
                {
                    const int cols = static_cast<int>(std::ceil(widthDip / kCheckerSizeDip));
                    const int rows = static_cast<int>(std::ceil(heightDip / kCheckerSizeDip));
                    for (int row = 0; row < rows; ++row)
                    {
                        for (int col = (row % 2); col < cols; col += 2)
                        {
                            const float left = static_cast<float>(col) * kCheckerSizeDip;
                            const float top = static_cast<float>(row) * kCheckerSizeDip;
                            ctx->FillRectangle(D2D1::RectF(left, top, left + kCheckerSizeDip, top + kCheckerSizeDip), tileBrush.Get());
                        }
                    }
                }
                return;
            }

            ctx->Clear(m_isDarkMode ? ColorFromRgb(0x1E1E1Eu) : ColorFromRgb(0xFFFFFFu));
        }

        void RenderErrorWithGdi() const noexcept
        {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(m_hwnd, &ps);
            if (hdc == nullptr)
            {
                return;
            }
            RECT rc{};
            GetClientRect(m_hwnd, &rc);
            const COLORREF bgColor = m_isDarkMode ? RGB(0x1E, 0x1E, 0x1E) : RGB(0xFF, 0xFF, 0xFF);
            const COLORREF fgColor = m_isDarkMode ? RGB(0xE6, 0xE6, 0xE6) : RGB(0x22, 0x22, 0x22);
            HBRUSH brush = CreateSolidBrush(bgColor);
            if (brush != nullptr)
            {
                FillRect(hdc, &rc, brush);
                DeleteObject(brush);
            }
            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, fgColor);
            const std::wstring msg = m_errorMessage.empty() ? L"Unable to render SVG." : m_errorMessage;
            DrawTextW(hdc, msg.c_str(), static_cast<int>(msg.size()), &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            EndPaint(m_hwnd, &ps);
        }

        void OnPaint()
        {
            if (FAILED(EnsureDeviceAndSvg()) || !m_svgDoc || !m_targetBitmap)
            {
                RenderErrorWithGdi();
                return;
            }

            PAINTSTRUCT ps{};
            BeginPaint(m_hwnd, &ps);

            RECT rc{};
            GetClientRect(m_hwnd, &rc);
            const float dpiScale = static_cast<float>(m_dpi) / 96.0f;
            const float widthDip = static_cast<float>(std::max<LONG>(1, rc.right - rc.left)) / dpiScale;
            const float heightDip = static_cast<float>(std::max<LONG>(1, rc.bottom - rc.top)) / dpiScale;

            ID2D1DeviceContext5* ctx = m_d2d.GetD2DDeviceContext();
            ctx->SetTarget(m_targetBitmap.Get());
            ctx->BeginDraw();
            ctx->SetTransform(D2D1::Matrix3x2F::Identity());
            DrawBackground(ctx, widthDip, heightDip);

            // Aspect-ratio-preserving base fit with modest margin.
            constexpr float kMarginDip = 12.0f;
            const float availW = std::max(1.0f, widthDip - 2.0f * kMarginDip);
            const float availH = std::max(1.0f, heightDip - 2.0f * kMarginDip);
            const float fitScale = std::min(availW / m_naturalSize.width, availH / m_naturalSize.height);
            const float totalScale = fitScale * m_zoom;
            const float drawW = m_naturalSize.width * totalScale;
            const float drawH = m_naturalSize.height * totalScale;
            const float originX = (widthDip - drawW) * 0.5f + m_panX;
            const float originY = (heightDip - drawH) * 0.5f + m_panY;

            const D2D1_MATRIX_3X2_F transform =
                D2D1::Matrix3x2F::Scale(totalScale, totalScale) *
                D2D1::Matrix3x2F::Translation(originX, originY);
            ctx->SetTransform(transform);
            ctx->DrawSvgDocument(m_svgDoc.Get());

            const HRESULT drawHr = ctx->EndDraw();
            ctx->SetTarget(nullptr);

            if (drawHr == D2DERR_RECREATE_TARGET)
            {
                ReleaseRenderResources();
            }
            else if (SUCCEEDED(drawHr) && m_swapChain)
            {
                const HRESULT presentHr = m_swapChain->Present(1, 0);
                if (presentHr == DXGI_ERROR_DEVICE_REMOVED || presentHr == DXGI_ERROR_DEVICE_RESET)
                {
                    ReleaseRenderResources();
                }
            }

            EndPaint(m_hwnd, &ps);
        }

        void OnMouseWheel(WPARAM wParam, LPARAM lParam) noexcept
        {
            if ((GET_KEYSTATE_WPARAM(wParam) & MK_CONTROL) == 0)
            {
                return;
            }
            const short delta = GET_WHEEL_DELTA_WPARAM(wParam);
            if (delta == 0)
            {
                return;
            }

            RECT rc{};
            GetClientRect(m_hwnd, &rc);
            const float dpiScale = static_cast<float>(m_dpi) / 96.0f;
            const float widthDip = static_cast<float>(std::max<LONG>(1, rc.right - rc.left)) / dpiScale;
            const float heightDip = static_cast<float>(std::max<LONG>(1, rc.bottom - rc.top)) / dpiScale;

            POINT pt{ static_cast<LONG>(static_cast<short>(LOWORD(lParam))), static_cast<LONG>(static_cast<short>(HIWORD(lParam))) };
            ScreenToClient(m_hwnd, &pt);
            const float cursorX = static_cast<float>(pt.x) / dpiScale;
            const float cursorY = static_cast<float>(pt.y) / dpiScale;

            const float steps = static_cast<float>(delta) / static_cast<float>(WHEEL_DELTA);
            const float oldZoom = m_zoom;
            const float newZoom = std::clamp(oldZoom * std::pow(kZoomStep, steps), kMinZoom, kMaxZoom);
            if (std::fabs(newZoom - oldZoom) < 1e-5f)
            {
                return;
            }

            // Keep the SVG point under the cursor stationary while zooming.
            const float centerOffsetX = cursorX - widthDip * 0.5f;
            const float centerOffsetY = cursorY - heightDip * 0.5f;
            const float ratio = newZoom / oldZoom;
            m_panX = centerOffsetX - (centerOffsetX - m_panX) * ratio;
            m_panY = centerOffsetY - (centerOffsetY - m_panY) * ratio;
            m_zoom = newZoom;

            InvalidateRect(m_hwnd, nullptr, FALSE);
        }

        void HandleResizeEvent() noexcept
        {
            if (!m_args.embedded)
            {
                return;
            }
            if (!IsWindow(m_args.hwndParent))
            {
                DestroyWindow(m_hwnd);
                return;
            }
            RECT rc{};
            if (GetClientRect(m_args.hwndParent, &rc))
            {
                const int w = std::max<int>(1, rc.right - rc.left);
                const int h = std::max<int>(1, rc.bottom - rc.top);
                SetWindowPos(m_hwnd, nullptr, 0, 0, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
        }

        int RunMessageLoop()
        {
            MSG msg{};
            for (;;)
            {
                const DWORD handleCount = (m_resizeEvent != nullptr) ? 1u : 0u;
                HANDLE handles[1]{ m_resizeEvent };
                const DWORD waitRes = MsgWaitForMultipleObjects(
                    handleCount,
                    handleCount > 0 ? handles : nullptr,
                    FALSE,
                    INFINITE,
                    QS_ALLINPUT);

                if (handleCount > 0 && waitRes == WAIT_OBJECT_0)
                {
                    HandleResizeEvent();
                    continue;
                }

                if (waitRes == WAIT_FAILED)
                {
                    break;
                }

                while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
                {
                    if (msg.message == WM_QUIT)
                    {
                        return static_cast<int>(msg.wParam);
                    }
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
            }
            return 0;
        }

        LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam)
        {
            switch (message)
            {
            case WM_ERASEBKGND:
                return 1;
            case WM_PAINT:
                OnPaint();
                return 0;
            case WM_SIZE:
                ResizeSwapChain();
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return 0;
            case WM_DPICHANGED:
                m_dpi = HIWORD(wParam);
                if (m_d2d.IsInitialized())
                {
                    m_d2d.GetD2DDeviceContext()->SetDpi(static_cast<float>(m_dpi), static_cast<float>(m_dpi));
                }
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return 0;
            case WM_SETTINGCHANGE:
                m_isDarkMode = WindowsColors::is_dark_mode();
                m_settings = LoadSvgSettingsFromFile(GetDefaultSvgSettingsPath());
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return 0;
            case WM_MOUSEWHEEL:
                OnMouseWheel(wParam, lParam);
                return 0;
            case WM_LBUTTONDOWN:
                SetFocus(m_hwnd);
                m_dragging = true;
                m_lastDragPt.x = static_cast<LONG>(static_cast<short>(LOWORD(lParam)));
                m_lastDragPt.y = static_cast<LONG>(static_cast<short>(HIWORD(lParam)));
                SetCapture(m_hwnd);
                return 0;
            case WM_MOUSEMOVE:
                if (m_dragging)
                {
                    const POINT pt{ static_cast<LONG>(static_cast<short>(LOWORD(lParam))), static_cast<LONG>(static_cast<short>(HIWORD(lParam))) };
                    const float dpiScale = static_cast<float>(m_dpi) / 96.0f;
                    m_panX += static_cast<float>(pt.x - m_lastDragPt.x) / dpiScale;
                    m_panY += static_cast<float>(pt.y - m_lastDragPt.y) / dpiScale;
                    m_lastDragPt = pt;
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
                return 0;
            case WM_LBUTTONUP:
                if (m_dragging)
                {
                    m_dragging = false;
                    ReleaseCapture();
                }
                return 0;
            case WM_LBUTTONDBLCLK:
                m_zoom = 1.0f;
                m_panX = 0.0f;
                m_panY = 0.0f;
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return 0;
            case WM_TIMER:
                if (wParam == kParentWatchTimerId && m_args.embedded && !IsWindow(m_args.hwndParent))
                {
                    DestroyWindow(m_hwnd);
                }
                return 0;
            case WM_DESTROY:
                if (m_args.embedded)
                {
                    KillTimer(m_hwnd, kParentWatchTimerId);
                }
                ReleaseRenderResources();
                PostQuitMessage(0);
                return 0;
            default:
                break;
            }
            return DefWindowProcW(m_hwnd, message, wParam, lParam);
        }

        static LRESULT CALLBACK StaticWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
        {
            SvgPreviewWindow* self = nullptr;
            if (message == WM_NCCREATE)
            {
                const auto* cs = static_cast<const CREATESTRUCTW*>(std::bit_cast<void*>(lParam));
                self = static_cast<SvgPreviewWindow*>(cs->lpCreateParams);
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, static_cast<LONG_PTR>(std::bit_cast<uintptr_t>(self)));
                self->m_hwnd = hwnd;
            }
            else
            {
                const uintptr_t raw = static_cast<uintptr_t>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
                self = static_cast<SvgPreviewWindow*>(std::bit_cast<void*>(raw));
            }
            if (self != nullptr)
            {
                return self->HandleMessage(message, wParam, lParam);
            }
            return DefWindowProcW(hwnd, message, wParam, lParam);
        }
    };
}

int APIENTRY wWinMain(
    _In_ HINSTANCE hInstance,
    _In_opt_ HINSTANCE /*hPrevInstance*/,
    _In_ LPWSTR /*lpCmdLine*/,
    _In_ int nCmdShow)
{
    try
    {
        DPIAware::EnableDPIAwarenessForThisProcess();

        std::filesystem::path logFilePath(PTSettingsHelper::get_local_low_folder_location());
        logFilePath.append(LogSettings::svgPrevLogPath);
        Logger::init(LogSettings::svgPrevLoggerName, logFilePath.wstring(), PTSettingsHelper::get_log_settings_file_location());

        CommandLineArgs args;
        if (!ParseCommandLine(args))
        {
            Logger::error(L"Invalid command line arguments for PowerToys.SvgPreviewHandler.");
            return 1;
        }

        SvgPreviewWindow window(std::move(args));
        return window.Run(hInstance, nCmdShow);
    }
    catch (const std::exception& ex)
    {
        Logger::error("Unhandled exception in PowerToys.SvgPreviewHandler: {}", ex.what());
        return 1;
    }
    catch (...)
    {
        Logger::error("Unhandled unknown exception in PowerToys.SvgPreviewHandler.");
        return 1;
    }
}
