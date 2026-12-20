#include "pch.h"

#include "MarkdownParser.h"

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
#include <limits>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace
{
    constexpr wchar_t kWindowClassName[] = L"PowerToys_MarkdownPreviewHandler_Window";
    constexpr UINT_PTR kParentWatchTimerId = 1;
    constexpr UINT kParentWatchIntervalMs = 250;
    constexpr size_t kMaxMarkdownFileBytes = 16u * 1024u * 1024u;
    constexpr float kPaddingX = 28.0f;
    constexpr float kPaddingTop = 22.0f;
    constexpr float kPaddingBottom = 32.0f;
    constexpr float kWheelScrollDip = 48.0f;
    constexpr float kLineScrollDip = 28.0f;

    struct CommandLineArgs
    {
        std::wstring filePath;
        HWND hwndParent{ nullptr };
        RECT parentRect{ 0, 0, 880, 680 };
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

    bool ReadFileUtf8(const std::filesystem::path& path, std::string& outText, std::wstring& outError)
    {
        outText.clear();
        outError.clear();

        std::error_code ec;
        const auto size = std::filesystem::file_size(path, ec);
        if (ec)
        {
            outError = L"Unable to access Markdown file.";
            return false;
        }
        if (size > kMaxMarkdownFileBytes)
        {
            outError = L"Markdown file exceeds the maximum supported size.";
            return false;
        }
        if (size == 0)
        {
            return true;
        }

        std::ifstream file(path, std::ios::binary);
        if (!file.is_open())
        {
            outError = L"Unable to open Markdown file.";
            return false;
        }

        outText.resize(static_cast<size_t>(size));
        file.read(outText.data(), static_cast<std::streamsize>(outText.size()));
        outText.resize(static_cast<size_t>(file.gcount()));
        return true;
    }

    D2D1_COLOR_F RgbColor(uint32_t rgb, float alpha = 1.0f) noexcept
    {
        return D2D1::ColorF(
            static_cast<float>((rgb >> 16) & 0xFFu) / 255.0f,
            static_cast<float>((rgb >> 8) & 0xFFu) / 255.0f,
            static_cast<float>(rgb & 0xFFu) / 255.0f,
            alpha);
    }

    struct ThemePalette
    {
        D2D1_COLOR_F background{};
        D2D1_COLOR_F text{};
        D2D1_COLOR_F heading{};
        D2D1_COLOR_F muted{};
        D2D1_COLOR_F rule{};
        D2D1_COLOR_F link{};
        D2D1_COLOR_F codeBg{};
        D2D1_COLOR_F codeBorder{};
        D2D1_COLOR_F inlineCodeBg{};
        D2D1_COLOR_F quoteBar{};
        D2D1_COLOR_F quoteBg{};
        D2D1_COLOR_F tableHeaderBg{};
        D2D1_COLOR_F tableBorder{};
        D2D1_COLOR_F accent{};
    };

    ThemePalette MakePalette(bool darkMode) noexcept
    {
        if (darkMode)
        {
            return {
                .background = RgbColor(0x1E1E1Eu),
                .text = RgbColor(0xE6E6E6u),
                .heading = RgbColor(0xFFFFFFu),
                .muted = RgbColor(0x9E9E9Eu),
                .rule = RgbColor(0x3C3F44u),
                .link = RgbColor(0x6CB6FFu),
                .codeBg = RgbColor(0x282A2Eu),
                .codeBorder = RgbColor(0x3C3F44u),
                .inlineCodeBg = RgbColor(0x33363Bu),
                .quoteBar = RgbColor(0x4A9EFFu),
                .quoteBg = RgbColor(0x25272Bu),
                .tableHeaderBg = RgbColor(0x2D3138u),
                .tableBorder = RgbColor(0x444850u),
                .accent = RgbColor(0x4A9EFFu),
            };
        }
        return {
            .background = RgbColor(0xFFFFFFu),
            .text = RgbColor(0x1F1F1Fu),
            .heading = RgbColor(0x111111u),
            .muted = RgbColor(0x6B6B6Bu),
            .rule = RgbColor(0xD8DEE4u),
            .link = RgbColor(0x0969DAu),
            .codeBg = RgbColor(0xF6F8FAu),
            .codeBorder = RgbColor(0xD8DEE4u),
            .inlineCodeBg = RgbColor(0xEFF1F3u),
            .quoteBar = RgbColor(0x0969DAu),
            .quoteBg = RgbColor(0xF6F8FAu),
            .tableHeaderBg = RgbColor(0xF0F3F6u),
            .tableBorder = RgbColor(0xD0D7DEu),
            .accent = RgbColor(0x0969DAu),
        };
    }

    struct StyledTextBuffer
    {
        std::wstring text;
        struct RangeStyle
        {
            DWRITE_TEXT_RANGE range{};
            uint8_t style{ 0 };
        };
        std::vector<RangeStyle> ranges;
    };

    StyledTextBuffer FlattenSpans(const std::vector<MarkdownInlineSpan>& spans)
    {
        StyledTextBuffer buf;
        for (const auto& span : spans)
        {
            const UINT32 start = static_cast<UINT32>(buf.text.size());
            if (HasInlineStyle(span.style, MarkdownInlineStyle::Image))
            {
                buf.text.append(L"[image");
                if (!span.text.empty())
                {
                    buf.text.append(L": ");
                    buf.text.append(span.text);
                }
                buf.text.push_back(L']');
            }
            else
            {
                buf.text.append(span.text);
            }
            const UINT32 len = static_cast<UINT32>(buf.text.size()) - start;
            if (len > 0 && span.style != 0)
            {
                buf.ranges.push_back({ { start, len }, span.style });
            }
        }
        return buf;
    }

    void ApplyInlineFormatting(
        IDWriteTextLayout* layout,
        const StyledTextBuffer& buf,
        std::vector<DWRITE_TEXT_RANGE>& outInlineCodeRanges,
        std::vector<DWRITE_TEXT_RANGE>& outLinkRanges,
        std::vector<DWRITE_TEXT_RANGE>& outImageRanges)
    {
        for (const auto& rs : buf.ranges)
        {
            if (HasInlineStyle(rs.style, MarkdownInlineStyle::Bold))
            {
                layout->SetFontWeight(DWRITE_FONT_WEIGHT_BOLD, rs.range);
            }
            if (HasInlineStyle(rs.style, MarkdownInlineStyle::Italic))
            {
                layout->SetFontStyle(DWRITE_FONT_STYLE_ITALIC, rs.range);
            }
            if (HasInlineStyle(rs.style, MarkdownInlineStyle::Strikethrough))
            {
                layout->SetStrikethrough(TRUE, rs.range);
            }
            if (HasInlineStyle(rs.style, MarkdownInlineStyle::Code))
            {
                layout->SetFontFamilyName(L"Consolas", rs.range);
                layout->SetFontSize(13.0f, rs.range);
                outInlineCodeRanges.push_back(rs.range);
            }
            if (HasInlineStyle(rs.style, MarkdownInlineStyle::Link))
            {
                layout->SetUnderline(TRUE, rs.range);
                outLinkRanges.push_back(rs.range);
            }
            if (HasInlineStyle(rs.style, MarkdownInlineStyle::Image))
            {
                layout->SetFontStyle(DWRITE_FONT_STYLE_ITALIC, rs.range);
                outImageRanges.push_back(rs.range);
            }
        }
    }

    struct LayoutTableCell
    {
        ComPtr<IDWriteTextLayout> layout;
        std::vector<DWRITE_TEXT_RANGE> inlineCodeRanges;
        std::vector<DWRITE_TEXT_RANGE> linkRanges;
        std::vector<DWRITE_TEXT_RANGE> imageRanges;
        float x{ 0.0f };
        float width{ 0.0f };
    };

    struct LayoutTableRow
    {
        std::vector<LayoutTableCell> cells;
        float y{ 0.0f };
        float height{ 0.0f };
        bool isHeader{ false };
    };

    struct LayoutBlock
    {
        MarkdownBlockType type{ MarkdownBlockType::Paragraph };
        int headingLevel{ 0 };
        int blockquoteDepth{ 0 };
        MarkdownListKind listKind{ MarkdownListKind::None };
        int listDepth{ 0 };
        int orderedIndex{ 0 };
        bool taskChecked{ false };
        float top{ 0.0f };
        float height{ 0.0f };
        float x{ 0.0f };
        float width{ 0.0f };
        float textX{ 0.0f };
        float textY{ 0.0f };
        ComPtr<IDWriteTextLayout> layout;
        ComPtr<IDWriteTextLayout> langLayout;
        ComPtr<IDWriteTextLayout> markerLayout;
        std::vector<DWRITE_TEXT_RANGE> inlineCodeRanges;
        std::vector<DWRITE_TEXT_RANGE> linkRanges;
        std::vector<DWRITE_TEXT_RANGE> imageRanges;
        std::vector<LayoutTableRow> tableRows;
    };

    class MarkdownPreviewWindow
    {
    public:
        explicit MarkdownPreviewWindow(CommandLineArgs args) :
            m_args(std::move(args))
        {
        }

        ~MarkdownPreviewWindow() noexcept
        {
            DiscardDeviceResources();
            if (m_resizeEvent != nullptr)
            {
                CloseHandle(m_resizeEvent);
                m_resizeEvent = nullptr;
            }
        }

        MarkdownPreviewWindow(const MarkdownPreviewWindow&) = delete;
        MarkdownPreviewWindow& operator=(const MarkdownPreviewWindow&) = delete;
        MarkdownPreviewWindow(MarkdownPreviewWindow&&) = delete;
        MarkdownPreviewWindow& operator=(MarkdownPreviewWindow&&) = delete;

        int Run(HINSTANCE hInstance, int nCmdShow)
        {
            if (m_args.embedded && !IsWindow(m_args.hwndParent))
            {
                return 0;
            }

            std::string utf8;
            std::wstring readError;
            if (!ReadFileUtf8(m_args.filePath, utf8, readError))
            {
                Logger::error(L"Failed to read Markdown file '{}': {}", m_args.filePath, readError);
                m_doc = ParseMarkdown(readError);
            }
            else if (utf8.empty())
            {
                m_doc = ParseMarkdown(L"");
            }
            else
            {
                m_doc = ParseMarkdownUtf8(utf8);
            }

            m_isDarkMode = WindowsColors::is_dark_mode();
            m_palette = MakePalette(m_isDarkMode);

            if (FAILED(InitializeFactories()))
            {
                Logger::error(L"Failed to initialize Direct2D/DirectWrite factories.");
                return 1;
            }

            WNDCLASSEXW wc{};
            wc.cbSize = sizeof(wc);
            wc.style = CS_HREDRAW | CS_VREDRAW;
            wc.lpfnWndProc = StaticWndProc;
            wc.hInstance = hInstance;
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.lpszClassName = kWindowClassName;
            RegisterClassExW(&wc);

            const DWORD style = (m_args.embedded ? (WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN) : WS_OVERLAPPEDWINDOW) | WS_VSCROLL;
            const int x = m_args.embedded ? m_args.parentRect.left : CW_USEDEFAULT;
            const int y = m_args.embedded ? m_args.parentRect.top : CW_USEDEFAULT;
            const int w = m_args.embedded ? std::max<int>(1, m_args.parentRect.right - m_args.parentRect.left) : 920;
            const int h = m_args.embedded ? std::max<int>(1, m_args.parentRect.bottom - m_args.parentRect.top) : 720;

            const std::wstring title = m_args.embedded ? L"PowerToys Markdown Preview" : (std::filesystem::path(m_args.filePath).filename().wstring() + L" - Markdown Preview");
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
                Logger::error(L"CreateWindowExW failed for Markdown preview window. Error: {}", GetLastError());
                return 1;
            }

            ApplyScrollbarTheme();
            DPIAware::GetScreenDPIForWindow(m_hwnd, m_dpi);
            if (m_dpi == 0)
            {
                m_dpi = 96;
            }

            if (m_args.embedded)
            {
                m_resizeEvent = CreateEventW(nullptr, FALSE, FALSE, CommonSharedConstants::MARKDOWN_PREVIEW_RESIZE_EVENT);
                SetTimer(m_hwnd, kParentWatchTimerId, kParentWatchIntervalMs, nullptr);
            }

            RebuildLayout();
            ShowWindow(m_hwnd, m_args.embedded ? SW_SHOW : nCmdShow);
            UpdateWindow(m_hwnd);

            return RunMessageLoop();
        }

    private:
        CommandLineArgs m_args;
        HWND m_hwnd{ nullptr };
        HANDLE m_resizeEvent{ nullptr };
        MarkdownDocument m_doc;
        bool m_isDarkMode{ false };
        ThemePalette m_palette{};
        UINT m_dpi{ 96 };

        ComPtr<ID2D1Factory> m_d2dFactory;
        ComPtr<IDWriteFactory> m_dwriteFactory;
        ComPtr<IDWriteTextFormat> m_bodyFormat;
        ComPtr<IDWriteTextFormat> m_codeFormat;
        ComPtr<IDWriteTextFormat> m_langFormat;
        ComPtr<IDWriteTextFormat> m_tableHeaderFormat;
        ComPtr<IDWriteTextFormat> m_headingFormats[6];

        ComPtr<ID2D1HwndRenderTarget> m_renderTarget;
        ComPtr<ID2D1SolidColorBrush> m_textBrush;
        ComPtr<ID2D1SolidColorBrush> m_headingBrush;
        ComPtr<ID2D1SolidColorBrush> m_mutedBrush;
        ComPtr<ID2D1SolidColorBrush> m_ruleBrush;
        ComPtr<ID2D1SolidColorBrush> m_linkBrush;
        ComPtr<ID2D1SolidColorBrush> m_codeBgBrush;
        ComPtr<ID2D1SolidColorBrush> m_codeBorderBrush;
        ComPtr<ID2D1SolidColorBrush> m_inlineCodeBgBrush;
        ComPtr<ID2D1SolidColorBrush> m_quoteBarBrush;
        ComPtr<ID2D1SolidColorBrush> m_quoteBgBrush;
        ComPtr<ID2D1SolidColorBrush> m_tableHeaderBgBrush;
        ComPtr<ID2D1SolidColorBrush> m_tableBorderBrush;
        ComPtr<ID2D1SolidColorBrush> m_accentBrush;

        std::vector<LayoutBlock> m_layoutBlocks;
        float m_contentHeight{ 0.0f };
        float m_viewportWidthDip{ 800.0f };
        float m_viewportHeightDip{ 600.0f };
        float m_scrollY{ 0.0f };
        bool m_brushesApplied{ false };

        void ApplyScrollbarTheme() const noexcept
        {
            if (m_hwnd != nullptr)
            {
                SetWindowTheme(m_hwnd, m_isDarkMode ? L"DarkMode_Explorer" : L"Explorer", nullptr);
            }
        }

        HRESULT InitializeFactories() noexcept
        {
            HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, m_d2dFactory.GetAddressOf());
            if (FAILED(hr))
            {
                return hr;
            }
            ComPtr<IUnknown> rawDWriteFactory;
            hr = DWriteCreateFactory(
                DWRITE_FACTORY_TYPE_SHARED,
                __uuidof(IDWriteFactory),
                rawDWriteFactory.GetAddressOf());
            if (FAILED(hr))
            {
                return hr;
            }
            hr = rawDWriteFactory.As(&m_dwriteFactory);
            if (FAILED(hr))
            {
                return hr;
            }

            hr = m_dwriteFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 14.5f, L"", &m_bodyFormat);
            if (FAILED(hr))
            {
                return hr;
            }
            m_bodyFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);

            hr = m_dwriteFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 14.0f, L"", &m_tableHeaderFormat);
            if (FAILED(hr))
            {
                return hr;
            }
            m_tableHeaderFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);

            hr = m_dwriteFactory->CreateTextFormat(L"Consolas", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 13.0f, L"", &m_codeFormat);
            if (FAILED(hr))
            {
                return hr;
            }
            m_codeFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);

            hr = m_dwriteFactory->CreateTextFormat(L"Consolas", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 11.0f, L"", &m_langFormat);
            if (FAILED(hr))
            {
                return hr;
            }

            constexpr float headingSizes[6]{ 28.0f, 22.0f, 18.0f, 15.5f, 14.0f, 13.5f };
            for (int idx = 0; idx < 6; ++idx)
            {
                hr = m_dwriteFactory->CreateTextFormat(
                    L"Segoe UI",
                    nullptr,
                    DWRITE_FONT_WEIGHT_SEMI_BOLD,
                    DWRITE_FONT_STYLE_NORMAL,
                    DWRITE_FONT_STRETCH_NORMAL,
                    headingSizes[idx],
                    L"",
                    &m_headingFormats[idx]);
                if (FAILED(hr))
                {
                    return hr;
                }
                m_headingFormats[idx]->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
            }
            return S_OK;
        }

        void UpdateBrushColors() const noexcept
        {
            if (!m_renderTarget)
            {
                return;
            }
            m_textBrush->SetColor(m_palette.text);
            m_headingBrush->SetColor(m_palette.heading);
            m_mutedBrush->SetColor(m_palette.muted);
            m_ruleBrush->SetColor(m_palette.rule);
            m_linkBrush->SetColor(m_palette.link);
            m_codeBgBrush->SetColor(m_palette.codeBg);
            m_codeBorderBrush->SetColor(m_palette.codeBorder);
            m_inlineCodeBgBrush->SetColor(m_palette.inlineCodeBg);
            m_quoteBarBrush->SetColor(m_palette.quoteBar);
            m_quoteBgBrush->SetColor(m_palette.quoteBg);
            m_tableHeaderBgBrush->SetColor(m_palette.tableHeaderBg);
            m_tableBorderBrush->SetColor(m_palette.tableBorder);
            m_accentBrush->SetColor(m_palette.accent);
        }

        HRESULT EnsureDeviceResources() noexcept
        {
            if (m_renderTarget)
            {
                return S_OK;
            }
            RECT rc{};
            GetClientRect(m_hwnd, &rc);
            const D2D1_SIZE_U size = D2D1::SizeU(
                static_cast<UINT32>(std::max<LONG>(1, rc.right - rc.left)),
                static_cast<UINT32>(std::max<LONG>(1, rc.bottom - rc.top)));

            HRESULT hr = m_d2dFactory->CreateHwndRenderTarget(
                D2D1::RenderTargetProperties(),
                D2D1::HwndRenderTargetProperties(m_hwnd, size),
                &m_renderTarget);
            if (FAILED(hr))
            {
                return hr;
            }
            m_renderTarget->SetDpi(static_cast<float>(m_dpi), static_cast<float>(m_dpi));

            auto makeBrush = [&](const D2D1_COLOR_F& color, ComPtr<ID2D1SolidColorBrush>& out) noexcept -> HRESULT {
                return m_renderTarget->CreateSolidColorBrush(color, &out);
            };
            if (FAILED(hr = makeBrush(m_palette.text, m_textBrush)) ||
                FAILED(hr = makeBrush(m_palette.heading, m_headingBrush)) ||
                FAILED(hr = makeBrush(m_palette.muted, m_mutedBrush)) ||
                FAILED(hr = makeBrush(m_palette.rule, m_ruleBrush)) ||
                FAILED(hr = makeBrush(m_palette.link, m_linkBrush)) ||
                FAILED(hr = makeBrush(m_palette.codeBg, m_codeBgBrush)) ||
                FAILED(hr = makeBrush(m_palette.codeBorder, m_codeBorderBrush)) ||
                FAILED(hr = makeBrush(m_palette.inlineCodeBg, m_inlineCodeBgBrush)) ||
                FAILED(hr = makeBrush(m_palette.quoteBar, m_quoteBarBrush)) ||
                FAILED(hr = makeBrush(m_palette.quoteBg, m_quoteBgBrush)) ||
                FAILED(hr = makeBrush(m_palette.tableHeaderBg, m_tableHeaderBgBrush)) ||
                FAILED(hr = makeBrush(m_palette.tableBorder, m_tableBorderBrush)) ||
                FAILED(hr = makeBrush(m_palette.accent, m_accentBrush)))
            {
                DiscardDeviceResources();
                return hr;
            }

            m_brushesApplied = false;
            ApplyDrawingEffects();
            return S_OK;
        }

        void DiscardDeviceResources() noexcept
        {
            m_brushesApplied = false;
            m_accentBrush.Reset();
            m_tableBorderBrush.Reset();
            m_tableHeaderBgBrush.Reset();
            m_quoteBgBrush.Reset();
            m_quoteBarBrush.Reset();
            m_inlineCodeBgBrush.Reset();
            m_codeBorderBrush.Reset();
            m_codeBgBrush.Reset();
            m_linkBrush.Reset();
            m_ruleBrush.Reset();
            m_mutedBrush.Reset();
            m_headingBrush.Reset();
            m_textBrush.Reset();
            m_renderTarget.Reset();
        }

        void ApplyDrawingEffects() noexcept
        {
            if (!m_renderTarget || m_brushesApplied)
            {
                return;
            }
            for (auto& block : m_layoutBlocks)
            {
                if (block.layout)
                {
                    for (const auto& range : block.linkRanges)
                    {
                        block.layout->SetDrawingEffect(m_linkBrush.Get(), range);
                    }
                    for (const auto& range : block.imageRanges)
                    {
                        block.layout->SetDrawingEffect(m_mutedBrush.Get(), range);
                    }
                }
                for (auto& row : block.tableRows)
                {
                    for (auto& cell : row.cells)
                    {
                        if (cell.layout)
                        {
                            for (const auto& range : cell.linkRanges)
                            {
                                cell.layout->SetDrawingEffect(m_linkBrush.Get(), range);
                            }
                            for (const auto& range : cell.imageRanges)
                            {
                                cell.layout->SetDrawingEffect(m_mutedBrush.Get(), range);
                            }
                        }
                    }
                }
            }
            m_brushesApplied = true;
        }

        void UpdateScrollBar() noexcept
        {
            if (m_hwnd == nullptr)
            {
                return;
            }
            const float maxScroll = std::max(0.0f, m_contentHeight - m_viewportHeightDip);
            m_scrollY = std::clamp(m_scrollY, 0.0f, maxScroll);

            SCROLLINFO si{};
            si.cbSize = sizeof(si);
            si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
            si.nMin = 0;
            si.nMax = static_cast<int>(std::ceil(std::max(1.0f, m_contentHeight)));
            si.nPage = static_cast<UINT>(std::max(1.0f, std::floor(m_viewportHeightDip)));
            si.nPos = static_cast<int>(std::lround(m_scrollY));
            SetScrollInfo(m_hwnd, SB_VERT, &si, TRUE);
        }

        void RebuildLayout()
        {
            if (m_hwnd == nullptr || !m_dwriteFactory)
            {
                return;
            }

            RECT rc{};
            GetClientRect(m_hwnd, &rc);
            const float dpiScale = static_cast<float>(m_dpi) / 96.0f;
            m_viewportWidthDip = static_cast<float>(std::max<LONG>(1, rc.right - rc.left)) / dpiScale;
            m_viewportHeightDip = static_cast<float>(std::max<LONG>(1, rc.bottom - rc.top)) / dpiScale;

            const float contentWidth = std::max(120.0f, m_viewportWidthDip - 2.0f * kPaddingX);
            m_layoutBlocks.clear();
            m_brushesApplied = false;

            float y = kPaddingTop;
            for (const auto& block : m_doc.blocks)
            {
                LayoutBlock lb;
                lb.type = block.type;
                lb.headingLevel = block.headingLevel;
                lb.blockquoteDepth = block.blockquoteDepth;
                lb.listKind = block.listKind;
                lb.listDepth = block.listDepth;
                lb.orderedIndex = block.orderedIndex;
                lb.taskChecked = block.taskChecked;
                lb.x = kPaddingX;
                lb.width = contentWidth;
                lb.top = y;

                switch (block.type)
                {
                case MarkdownBlockType::Heading:
                {
                    if (y > kPaddingTop)
                    {
                        y += (block.headingLevel <= 2) ? 10.0f : 6.0f;
                        lb.top = y;
                    }
                    const int idx = std::clamp(block.headingLevel, 1, 6) - 1;
                    const StyledTextBuffer buf = FlattenSpans(block.spans);
                    if (SUCCEEDED(m_dwriteFactory->CreateTextLayout(
                            buf.text.c_str(),
                            static_cast<UINT32>(buf.text.size()),
                            m_headingFormats[idx].Get(),
                            contentWidth,
                            100000.0f,
                            &lb.layout)))
                    {
                        ApplyInlineFormatting(lb.layout.Get(), buf, lb.inlineCodeRanges, lb.linkRanges, lb.imageRanges);
                        DWRITE_TEXT_METRICS metrics{};
                        lb.layout->GetMetrics(&metrics);
                        lb.textX = kPaddingX;
                        lb.textY = y;
                        lb.height = metrics.height + ((block.headingLevel <= 2) ? 8.0f : 0.0f);
                        y += lb.height + 10.0f;
                    }
                    break;
                }
                case MarkdownBlockType::Paragraph:
                {
                    const StyledTextBuffer buf = FlattenSpans(block.spans);
                    if (SUCCEEDED(m_dwriteFactory->CreateTextLayout(
                            buf.text.c_str(),
                            static_cast<UINT32>(buf.text.size()),
                            m_bodyFormat.Get(),
                            contentWidth,
                            100000.0f,
                            &lb.layout)))
                    {
                        ApplyInlineFormatting(lb.layout.Get(), buf, lb.inlineCodeRanges, lb.linkRanges, lb.imageRanges);
                        DWRITE_TEXT_METRICS metrics{};
                        lb.layout->GetMetrics(&metrics);
                        lb.textX = kPaddingX;
                        lb.textY = y;
                        lb.height = metrics.height;
                        y += lb.height + 12.0f;
                    }
                    break;
                }
                case MarkdownBlockType::CodeBlock:
                {
                    constexpr float kCardPadX = 14.0f;
                    constexpr float kCardPadY = 12.0f;
                    float headerExtra = 0.0f;
                    if (!block.codeLanguage.empty())
                    {
                        if (SUCCEEDED(m_dwriteFactory->CreateTextLayout(
                                block.codeLanguage.c_str(),
                                static_cast<UINT32>(block.codeLanguage.size()),
                                m_langFormat.Get(),
                                std::max(40.0f, contentWidth - 2.0f * kCardPadX),
                                40.0f,
                                &lb.langLayout)))
                        {
                            headerExtra = 18.0f;
                        }
                    }
                    if (SUCCEEDED(m_dwriteFactory->CreateTextLayout(
                            block.codeText.c_str(),
                            static_cast<UINT32>(block.codeText.size()),
                            m_codeFormat.Get(),
                            std::max(40.0f, contentWidth - 2.0f * kCardPadX),
                            100000.0f,
                            &lb.layout)))
                    {
                        DWRITE_TEXT_METRICS metrics{};
                        lb.layout->GetMetrics(&metrics);
                        lb.textX = kPaddingX + kCardPadX;
                        lb.textY = y + kCardPadY + headerExtra;
                        lb.height = std::max(20.0f, metrics.height) + 2.0f * kCardPadY + headerExtra;
                        y += lb.height + 14.0f;
                    }
                    break;
                }
                case MarkdownBlockType::Blockquote:
                {
                    const float indent = static_cast<float>(std::max(0, block.blockquoteDepth - 1)) * 16.0f;
                    constexpr float kBarGap = 14.0f;
                    constexpr float kPadY = 6.0f;
                    const float cardX = kPaddingX + indent;
                    const float cardW = std::max(80.0f, contentWidth - indent);
                    const StyledTextBuffer buf = FlattenSpans(block.spans);
                    if (SUCCEEDED(m_dwriteFactory->CreateTextLayout(
                            buf.text.c_str(),
                            static_cast<UINT32>(buf.text.size()),
                            m_bodyFormat.Get(),
                            std::max(40.0f, cardW - kBarGap - 10.0f),
                            100000.0f,
                            &lb.layout)))
                    {
                        ApplyInlineFormatting(lb.layout.Get(), buf, lb.inlineCodeRanges, lb.linkRanges, lb.imageRanges);
                        DWRITE_TEXT_METRICS metrics{};
                        lb.layout->GetMetrics(&metrics);
                        lb.x = cardX;
                        lb.width = cardW;
                        lb.textX = cardX + kBarGap;
                        lb.textY = y + kPadY;
                        lb.height = metrics.height + 2.0f * kPadY;
                        y += lb.height + 12.0f;
                    }
                    break;
                }
                case MarkdownBlockType::ListItem:
                {
                    const float indent = static_cast<float>(block.listDepth) * 20.0f;
                    constexpr float kMarkerWidth = 24.0f;
                    lb.x = kPaddingX + indent;
                    lb.textX = lb.x + kMarkerWidth;
                    lb.textY = y;
                    const float itemWidth = std::max(60.0f, contentWidth - indent - kMarkerWidth);

                    if (block.listKind == MarkdownListKind::Ordered)
                    {
                        const std::wstring marker = std::to_wstring(block.orderedIndex) + L".";
                        m_dwriteFactory->CreateTextLayout(
                            marker.c_str(),
                            static_cast<UINT32>(marker.size()),
                            m_bodyFormat.Get(),
                            kMarkerWidth - 4.0f,
                            30.0f,
                            &lb.markerLayout);
                    }
                    else if (block.listKind == MarkdownListKind::Unordered)
                    {
                        const wchar_t* bullet = (block.listDepth == 0) ? L"•" : ((block.listDepth == 1) ? L"◦" : L"▪");
                        m_dwriteFactory->CreateTextLayout(
                            bullet,
                            1,
                            m_bodyFormat.Get(),
                            kMarkerWidth - 4.0f,
                            30.0f,
                            &lb.markerLayout);
                    }

                    const StyledTextBuffer buf = FlattenSpans(block.spans);
                    if (SUCCEEDED(m_dwriteFactory->CreateTextLayout(
                            buf.text.c_str(),
                            static_cast<UINT32>(buf.text.size()),
                            m_bodyFormat.Get(),
                            itemWidth,
                            100000.0f,
                            &lb.layout)))
                    {
                        ApplyInlineFormatting(lb.layout.Get(), buf, lb.inlineCodeRanges, lb.linkRanges, lb.imageRanges);
                        DWRITE_TEXT_METRICS metrics{};
                        lb.layout->GetMetrics(&metrics);
                        lb.height = std::max(20.0f, metrics.height);
                        y += lb.height + 6.0f;
                    }
                    break;
                }
                case MarkdownBlockType::HorizontalRule:
                {
                    lb.top = y + 8.0f;
                    lb.height = 17.0f;
                    y += lb.height + 8.0f;
                    break;
                }
                case MarkdownBlockType::Table:
                {
                    const size_t colCount = block.tableHeader.size();
                    if (colCount == 0)
                    {
                        break;
                    }
                    const float colWidth = contentWidth / static_cast<float>(colCount);
                    constexpr float kCellPadX = 10.0f;
                    constexpr float kCellPadY = 7.0f;
                    float tableY = y;

                    auto buildRow = [&](const std::vector<MarkdownTableCell>& srcRow, bool isHeader) {
                        LayoutTableRow outRow;
                        outRow.y = tableY;
                        outRow.isHeader = isHeader;
                        float maxRowH = 28.0f;
                        outRow.cells.reserve(colCount);

                        for (size_t col = 0; col < colCount; ++col)
                        {
                            LayoutTableCell outCell;
                            outCell.x = kPaddingX + static_cast<float>(col) * colWidth;
                            outCell.width = colWidth;

                            if (col < srcRow.size())
                            {
                                const StyledTextBuffer buf = FlattenSpans(srcRow[col].spans);
                                IDWriteTextFormat* fmt = isHeader ? m_tableHeaderFormat.Get() : m_bodyFormat.Get();
                                if (SUCCEEDED(m_dwriteFactory->CreateTextLayout(
                                        buf.text.c_str(),
                                        static_cast<UINT32>(buf.text.size()),
                                        fmt,
                                        std::max(20.0f, colWidth - 2.0f * kCellPadX),
                                        100000.0f,
                                        &outCell.layout)))
                                {
                                    ApplyInlineFormatting(outCell.layout.Get(), buf, outCell.inlineCodeRanges, outCell.linkRanges, outCell.imageRanges);
                                    if (col < block.tableAligns.size())
                                    {
                                        switch (block.tableAligns[col])
                                        {
                                        case MarkdownTableAlign::Center:
                                            outCell.layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                                            break;
                                        case MarkdownTableAlign::Right:
                                            outCell.layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
                                            break;
                                        default:
                                            outCell.layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                                            break;
                                        }
                                    }
                                    DWRITE_TEXT_METRICS metrics{};
                                    outCell.layout->GetMetrics(&metrics);
                                    maxRowH = std::max(maxRowH, metrics.height + 2.0f * kCellPadY);
                                }
                            }
                            outRow.cells.push_back(std::move(outCell));
                        }
                        outRow.height = maxRowH;
                        tableY += maxRowH;
                        lb.tableRows.push_back(std::move(outRow));
                    };

                    buildRow(block.tableHeader, true);
                    for (const auto& bodyRow : block.tableRows)
                    {
                        buildRow(bodyRow, false);
                    }
                    lb.height = tableY - y;
                    y = tableY + 14.0f;
                    break;
                }
                }

                m_layoutBlocks.push_back(std::move(lb));
            }

            m_contentHeight = y + kPaddingBottom;
            ApplyDrawingEffects();
            UpdateScrollBar();
        }

        void DrawInlineCodeHighlights(
            IDWriteTextLayout* layout,
            float originX,
            float originY,
            const std::vector<DWRITE_TEXT_RANGE>& ranges) const noexcept
        {
            if (!layout || ranges.empty())
            {
                return;
            }
            for (const auto& range : ranges)
            {
                UINT32 hitCount = 0;
                layout->HitTestTextRange(range.startPosition, range.length, originX, originY, nullptr, 0, &hitCount);
                if (hitCount == 0)
                {
                    continue;
                }
                std::vector<DWRITE_HIT_TEST_METRICS> hits(hitCount);
                if (SUCCEEDED(layout->HitTestTextRange(range.startPosition, range.length, originX, originY, hits.data(), hitCount, &hitCount)))
                {
                    for (UINT32 idx = 0; idx < hitCount; ++idx)
                    {
                        const auto& h = hits[idx];
                        const D2D1_ROUNDED_RECT r = D2D1::RoundedRect(
                            D2D1::RectF(h.left - 2.0f, h.top - 0.5f, h.left + h.width + 2.0f, h.top + h.height + 0.5f),
                            3.0f,
                            3.0f);
                        m_renderTarget->FillRoundedRectangle(r, m_inlineCodeBgBrush.Get());
                    }
                }
            }
        }

        void DrawTaskCheckbox(float x, float y, bool checked) const noexcept
        {
            const D2D1_ROUNDED_RECT box = D2D1::RoundedRect(D2D1::RectF(x, y + 3.0f, x + 14.0f, y + 17.0f), 3.0f, 3.0f);
            if (checked)
            {
                m_renderTarget->FillRoundedRectangle(box, m_accentBrush.Get());
                ComPtr<ID2D1SolidColorBrush> checkBrush;
                if (SUCCEEDED(m_renderTarget->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White), &checkBrush)))
                {
                    m_renderTarget->DrawLine(D2D1::Point2F(x + 3.2f, y + 10.2f), D2D1::Point2F(x + 6.0f, y + 13.0f), checkBrush.Get(), 1.8f);
                    m_renderTarget->DrawLine(D2D1::Point2F(x + 6.0f, y + 13.0f), D2D1::Point2F(x + 11.0f, y + 7.2f), checkBrush.Get(), 1.8f);
                }
            }
            else
            {
                m_renderTarget->DrawRoundedRectangle(box, m_mutedBrush.Get(), 1.4f);
            }
        }

        void OnPaint()
        {
            PAINTSTRUCT ps{};
            BeginPaint(m_hwnd, &ps);

            if (FAILED(EnsureDeviceResources()))
            {
                EndPaint(m_hwnd, &ps);
                return;
            }

            m_renderTarget->BeginDraw();
            m_renderTarget->SetTransform(D2D1::Matrix3x2F::Identity());
            m_renderTarget->Clear(m_palette.background);
            m_renderTarget->SetTransform(D2D1::Matrix3x2F::Translation(0.0f, -m_scrollY));

            const float visTop = m_scrollY - 64.0f;
            const float visBottom = m_scrollY + m_viewportHeightDip + 64.0f;

            for (const auto& lb : m_layoutBlocks)
            {
                if (lb.top + lb.height < visTop || lb.top > visBottom)
                {
                    continue;
                }

                switch (lb.type)
                {
                case MarkdownBlockType::Heading:
                    if (lb.layout)
                    {
                        DrawInlineCodeHighlights(lb.layout.Get(), lb.textX, lb.textY, lb.inlineCodeRanges);
                        ID2D1SolidColorBrush* brush = (lb.headingLevel == 6) ? m_mutedBrush.Get() : m_headingBrush.Get();
                        m_renderTarget->DrawTextLayout(D2D1::Point2F(lb.textX, lb.textY), lb.layout.Get(), brush, D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
                        if (lb.headingLevel <= 2)
                        {
                            const float lineY = lb.top + lb.height - 2.0f;
                            m_renderTarget->DrawLine(D2D1::Point2F(lb.x, lineY), D2D1::Point2F(lb.x + lb.width, lineY), m_ruleBrush.Get(), 1.0f);
                        }
                    }
                    break;
                case MarkdownBlockType::Paragraph:
                    if (lb.layout)
                    {
                        DrawInlineCodeHighlights(lb.layout.Get(), lb.textX, lb.textY, lb.inlineCodeRanges);
                        m_renderTarget->DrawTextLayout(D2D1::Point2F(lb.textX, lb.textY), lb.layout.Get(), m_textBrush.Get(), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
                    }
                    break;
                case MarkdownBlockType::CodeBlock:
                {
                    const D2D1_ROUNDED_RECT card = D2D1::RoundedRect(
                        D2D1::RectF(lb.x, lb.top, lb.x + lb.width, lb.top + lb.height),
                        6.0f,
                        6.0f);
                    m_renderTarget->FillRoundedRectangle(card, m_codeBgBrush.Get());
                    m_renderTarget->DrawRoundedRectangle(card, m_codeBorderBrush.Get(), 1.0f);
                    if (lb.langLayout)
                    {
                        m_renderTarget->DrawTextLayout(D2D1::Point2F(lb.textX, lb.top + 8.0f), lb.langLayout.Get(), m_mutedBrush.Get());
                    }
                    if (lb.layout)
                    {
                        m_renderTarget->DrawTextLayout(D2D1::Point2F(lb.textX, lb.textY), lb.layout.Get(), m_textBrush.Get());
                    }
                    break;
                }
                case MarkdownBlockType::Blockquote:
                {
                    const D2D1_ROUNDED_RECT bg = D2D1::RoundedRect(
                        D2D1::RectF(lb.x, lb.top, lb.x + lb.width, lb.top + lb.height),
                        4.0f,
                        4.0f);
                    m_renderTarget->FillRoundedRectangle(bg, m_quoteBgBrush.Get());
                    m_renderTarget->FillRectangle(D2D1::RectF(lb.x, lb.top, lb.x + 3.5f, lb.top + lb.height), m_quoteBarBrush.Get());
                    if (lb.layout)
                    {
                        DrawInlineCodeHighlights(lb.layout.Get(), lb.textX, lb.textY, lb.inlineCodeRanges);
                        m_renderTarget->DrawTextLayout(D2D1::Point2F(lb.textX, lb.textY), lb.layout.Get(), m_mutedBrush.Get(), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
                    }
                    break;
                }
                case MarkdownBlockType::ListItem:
                    if (lb.listKind == MarkdownListKind::Task)
                    {
                        DrawTaskCheckbox(lb.x + 2.0f, lb.textY, lb.taskChecked);
                    }
                    else if (lb.markerLayout)
                    {
                        m_renderTarget->DrawTextLayout(D2D1::Point2F(lb.x + 2.0f, lb.textY), lb.markerLayout.Get(), m_mutedBrush.Get());
                    }
                    if (lb.layout)
                    {
                        DrawInlineCodeHighlights(lb.layout.Get(), lb.textX, lb.textY, lb.inlineCodeRanges);
                        m_renderTarget->DrawTextLayout(D2D1::Point2F(lb.textX, lb.textY), lb.layout.Get(), m_textBrush.Get(), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
                    }
                    break;
                case MarkdownBlockType::HorizontalRule:
                    m_renderTarget->DrawLine(D2D1::Point2F(lb.x, lb.top), D2D1::Point2F(lb.x + lb.width, lb.top), m_ruleBrush.Get(), 1.0f);
                    break;
                case MarkdownBlockType::Table:
                    for (const auto& row : lb.tableRows)
                    {
                        if (row.isHeader)
                        {
                            m_renderTarget->FillRectangle(
                                D2D1::RectF(lb.x, row.y, lb.x + lb.width, row.y + row.height),
                                m_tableHeaderBgBrush.Get());
                        }
                        for (const auto& cell : row.cells)
                        {
                            m_renderTarget->DrawRectangle(
                                D2D1::RectF(cell.x, row.y, cell.x + cell.width, row.y + row.height),
                                m_tableBorderBrush.Get(),
                                1.0f);
                            if (cell.layout)
                            {
                                DrawInlineCodeHighlights(cell.layout.Get(), cell.x + 10.0f, row.y + 7.0f, cell.inlineCodeRanges);
                                m_renderTarget->DrawTextLayout(
                                    D2D1::Point2F(cell.x + 10.0f, row.y + 7.0f),
                                    cell.layout.Get(),
                                    row.isHeader ? m_headingBrush.Get() : m_textBrush.Get(),
                                    D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
                            }
                        }
                    }
                    break;
                }
            }

            const HRESULT hr = m_renderTarget->EndDraw();
            if (hr == D2DERR_RECREATE_TARGET)
            {
                DiscardDeviceResources();
            }

            EndPaint(m_hwnd, &ps);
        }

        void ScrollTo(float newScrollY) noexcept
        {
            const float maxScroll = std::max(0.0f, m_contentHeight - m_viewportHeightDip);
            const float clamped = std::clamp(newScrollY, 0.0f, maxScroll);
            if (std::fabs(clamped - m_scrollY) > 0.25f)
            {
                m_scrollY = clamped;
                UpdateScrollBar();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
        }

        void OnVScroll(WPARAM wParam) noexcept
        {
            const WORD code = LOWORD(wParam);
            switch (code)
            {
            case SB_LINEUP:
                ScrollTo(m_scrollY - kLineScrollDip);
                break;
            case SB_LINEDOWN:
                ScrollTo(m_scrollY + kLineScrollDip);
                break;
            case SB_PAGEUP:
                ScrollTo(m_scrollY - std::max(40.0f, m_viewportHeightDip * 0.85f));
                break;
            case SB_PAGEDOWN:
                ScrollTo(m_scrollY + std::max(40.0f, m_viewportHeightDip * 0.85f));
                break;
            case SB_TOP:
                ScrollTo(0.0f);
                break;
            case SB_BOTTOM:
                ScrollTo(m_contentHeight);
                break;
            case SB_THUMBTRACK:
            case SB_THUMBPOSITION:
            {
                SCROLLINFO si{};
                si.cbSize = sizeof(si);
                si.fMask = SIF_TRACKPOS;
                if (GetScrollInfo(m_hwnd, SB_VERT, &si))
                {
                    ScrollTo(static_cast<float>(si.nTrackPos));
                }
                break;
            }
            default:
                break;
            }
        }

        void OnKeyDown(WPARAM wParam) noexcept
        {
            switch (wParam)
            {
            case VK_UP:
                ScrollTo(m_scrollY - kLineScrollDip);
                break;
            case VK_DOWN:
                ScrollTo(m_scrollY + kLineScrollDip);
                break;
            case VK_PRIOR:
                ScrollTo(m_scrollY - std::max(40.0f, m_viewportHeightDip * 0.85f));
                break;
            case VK_NEXT:
                ScrollTo(m_scrollY + std::max(40.0f, m_viewportHeightDip * 0.85f));
                break;
            case VK_HOME:
                ScrollTo(0.0f);
                break;
            case VK_END:
                ScrollTo(m_contentHeight);
                break;
            default:
                break;
            }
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
                if (m_renderTarget)
                {
                    const UINT w = static_cast<UINT>(std::max<int>(1, LOWORD(lParam)));
                    const UINT h = static_cast<UINT>(std::max<int>(1, HIWORD(lParam)));
                    m_renderTarget->Resize(D2D1::SizeU(w, h));
                }
                RebuildLayout();
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return 0;
            case WM_DPICHANGED:
                m_dpi = HIWORD(wParam);
                if (m_renderTarget)
                {
                    m_renderTarget->SetDpi(static_cast<float>(m_dpi), static_cast<float>(m_dpi));
                }
                RebuildLayout();
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return 0;
            case WM_SETTINGCHANGE:
            {
                const bool dark = WindowsColors::is_dark_mode();
                if (dark != m_isDarkMode)
                {
                    m_isDarkMode = dark;
                    m_palette = MakePalette(m_isDarkMode);
                    UpdateBrushColors();
                    ApplyScrollbarTheme();
                    InvalidateRect(m_hwnd, nullptr, FALSE);
                }
                return 0;
            }
            case WM_MOUSEWHEEL:
            {
                const short delta = GET_WHEEL_DELTA_WPARAM(wParam);
                const float steps = static_cast<float>(delta) / static_cast<float>(WHEEL_DELTA);
                ScrollTo(m_scrollY - steps * kWheelScrollDip);
                return 0;
            }
            case WM_VSCROLL:
                OnVScroll(wParam);
                return 0;
            case WM_KEYDOWN:
                OnKeyDown(wParam);
                return 0;
            case WM_LBUTTONDOWN:
                SetFocus(m_hwnd);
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
                DiscardDeviceResources();
                PostQuitMessage(0);
                return 0;
            default:
                break;
            }
            return DefWindowProcW(m_hwnd, message, wParam, lParam);
        }

        static LRESULT CALLBACK StaticWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
        {
            MarkdownPreviewWindow* self = nullptr;
            if (message == WM_NCCREATE)
            {
                const auto* cs = static_cast<const CREATESTRUCTW*>(std::bit_cast<void*>(lParam));
                self = static_cast<MarkdownPreviewWindow*>(cs->lpCreateParams);
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, static_cast<LONG_PTR>(std::bit_cast<uintptr_t>(self)));
                self->m_hwnd = hwnd;
            }
            else
            {
                const uintptr_t raw = static_cast<uintptr_t>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
                self = static_cast<MarkdownPreviewWindow*>(std::bit_cast<void*>(raw));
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
        logFilePath.append(LogSettings::mdPrevLogPath);
        Logger::init(LogSettings::mdPrevLoggerName, logFilePath.wstring(), PTSettingsHelper::get_log_settings_file_location());

        CommandLineArgs args;
        if (!ParseCommandLine(args))
        {
            Logger::error(L"Invalid command line arguments for PowerToys.MarkdownPreviewHandler.");
            return 1;
        }

        MarkdownPreviewWindow window(std::move(args));
        return window.Run(hInstance, nCmdShow);
    }
    catch (const std::exception& ex)
    {
        Logger::error("Unhandled exception in PowerToys.MarkdownPreviewHandler: {}", ex.what());
        return 1;
    }
    catch (...)
    {
        Logger::error("Unhandled unknown exception in PowerToys.MarkdownPreviewHandler.");
        return 1;
    }
}
