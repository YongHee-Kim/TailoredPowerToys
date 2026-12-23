#include "pch.h"
#include "EditorWindow.h"
#include "ClipboardHelper.h"
#include "resource.h"

#include <common/Display/dpi_aware.h>
#include <common/logger/logger.h>
#include <common/Themes/overseer_dwrite.h>

#include <algorithm>
#include <cmath>

namespace ColorPickerUI
{
    namespace
    {
        constexpr wchar_t kEditorClassName[] = L"PowerToys_ColorPicker_Editor";
        constexpr wchar_t kWindowTitle[] = L"Color Picker";

        constexpr float kDefaultWidthDip = 500.0f;
        constexpr float kDefaultHeightDip = 640.0f;
        constexpr float kMinWidthDip = 420.0f;
        constexpr float kMinHeightDip = 480.0f;
        constexpr float kMarginDip = 20.0f;
        constexpr float kRowHeightDip = 46.0f;
        constexpr float kRowGapDip = 8.0f;

        constexpr float kCornerDip = 2.0f;

        int DipToPx(float dip, UINT dpi) noexcept
        {
            return static_cast<int>(std::lround((dip * static_cast<float>(dpi)) / 96.0f));
        }

        constexpr float PxToDip(int px, UINT dpi) noexcept
        {
            return (static_cast<float>(px) * 96.0f) / static_cast<float>(std::max<UINT>(dpi, 1));
        }

        D2D1_COLOR_F ToD2D(ColorPickerCore::RgbColor c, float a = 1.0f) noexcept
        {
            return D2D1::ColorF(c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, a);
        }

        bool PointInRect(float x, float y, const D2D1_RECT_F& r) noexcept
        {
            return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
        }

        std::wstring Utf8ToWide(std::string_view text)
        {
            if (text.empty())
            {
                return {};
            }
            const int len = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
            if (len <= 0)
            {
                return std::wstring(text.begin(), text.end());
            }
            std::wstring out(static_cast<size_t>(len), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), len);
            return out;
        }

        D2D1_COLOR_F ContrastRingColor(ColorPickerCore::RgbColor c) noexcept
        {
            const float luma = (0.299f * c.r) + (0.587f * c.g) + (0.114f * c.b);
            return (luma > 145.0f) ? D2D1::ColorF(0.10f, 0.10f, 0.12f, 0.90f) : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.95f);
        }
    }

    EditorWindow::EditorWindow(
        HINSTANCE instance,
        ID2D1Factory* d2dFactory,
        IDWriteFactory* dwriteFactory,
        std::filesystem::path settingsPath,
        Callbacks callbacks) :
        m_instance(instance),
        m_d2dFactory(d2dFactory),
        m_dwriteFactory(dwriteFactory),
        m_settingsPath(std::move(settingsPath)),
        m_callbacks(std::move(callbacks))
    {
        m_settings = ColorPickerCore::MakeDefaultSettings();
        RebuildVisibleFormats();
    }

    EditorWindow::~EditorWindow()
    {
        ReleaseRenderResources();
        if (m_hwnd != nullptr)
        {
            DestroyWindow(m_hwnd);
            m_hwnd = nullptr;
        }
    }

    bool EditorWindow::Create()
    {
        if (m_hwnd != nullptr)
        {
            return true;
        }

        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = WindowProc;
        wc.hInstance = m_instance;
        wc.lpszClassName = kEditorClassName;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hIcon = LoadIconW(m_instance, MAKEINTRESOURCEW(IDI_COLORPICKER));
        wc.hIconSm = wc.hIcon;
        wc.style = CS_HREDRAW | CS_VREDRAW;

        if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        {
            Logger::error(L"Failed to register ColorPicker editor class: {}", GetLastError());
            return false;
        }

        DPIAware::GetScreenDPIForCursor(m_dpi);
        const int w = DipToPx(kDefaultWidthDip, m_dpi);
        const int h = DipToPx(kDefaultHeightDip, m_dpi);

        m_hwnd = CreateWindowExW(
            0,
            kEditorClassName,
            kWindowTitle,
            WS_OVERLAPPEDWINDOW,
            CW_USEDEFAULT,
            CW_USEDEFAULT,
            w,
            h,
            nullptr,
            nullptr,
            m_instance,
            this);
        if (m_hwnd == nullptr)
        {
            Logger::error(L"Failed to create ColorPicker editor window: {}", GetLastError());
            return false;
        }

        DPIAware::GetScreenDPIForWindow(m_hwnd, m_dpi);
        ApplyThemeAttributes();
        return true;
    }

    void EditorWindow::ApplyThemeAttributes() noexcept
    {
        if (m_hwnd == nullptr)
        {
            return;
        }

        Overseer::Refresh(); // The window may have been hidden and missed a change.
        Overseer::ApplyWindowChrome(m_hwnd);
    }

    void EditorWindow::SetState(
        const ColorPickerCore::ColorPickerSettings& settings,
        const std::vector<ColorPickerCore::RgbColor>& history)
    {
        m_settings = settings;
        m_history = history;
        RebuildVisibleFormats();
        if (m_copiedFormatIndex.has_value() && *m_copiedFormatIndex >= m_visibleFormats.size())
        {
            m_copiedFormatIndex.reset();
        }
        if (m_hwnd != nullptr)
        {
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
    }

    void EditorWindow::ShowWithColor(ColorPickerCore::RgbColor color)
    {
        m_activeColor = color;
        m_copiedFormatIndex.reset();
        ShowWindowIfNeeded();
    }

    void EditorWindow::ShowWindowIfNeeded()
    {
        if (m_hwnd == nullptr)
        {
            return;
        }

        ApplyThemeAttributes();
        if (IsIconic(m_hwnd))
        {
            ShowWindow(m_hwnd, SW_RESTORE);
        }
        else
        {
            ShowWindow(m_hwnd, SW_SHOW);
        }
        SetForegroundWindow(m_hwnd);
        InvalidateRect(m_hwnd, nullptr, FALSE);
    }

    void EditorWindow::RebuildVisibleFormats()
    {
        m_visibleFormats.clear();
        for (const auto& fmt : m_settings.colorFormats)
        {
            if (fmt.enabled)
            {
                m_visibleFormats.push_back(fmt);
            }
        }
    }

    void EditorWindow::EnsureRenderResources()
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

            if (FAILED(m_d2dFactory->CreateHwndRenderTarget(rtProps, hwndProps, m_renderTarget.put())))
            {
                return;
            }
            m_renderTarget->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
            m_brush.reset();
        }

        if (!m_brush && m_renderTarget)
        {
            m_renderTarget->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White), m_brush.put());
        }

        if (!m_fonts)
        {
            m_fonts = Overseer::LoadFontCollection(m_dwriteFactory, m_instance);
        }
        auto makeFormat = [&](wil::com_ptr<IDWriteTextFormat>& slot, const wchar_t* family, float size, DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT valign = DWRITE_PARAGRAPH_ALIGNMENT_CENTER) {
            if (!slot)
            {
                m_dwriteFactory->CreateTextFormat(family, m_fonts.get(), DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"en-US", slot.put());
                if (slot)
                {
                    slot->SetTextAlignment(align);
                    slot->SetParagraphAlignment(valign);
                    slot->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                }
            }
        };

        makeFormat(m_headingFormat, Overseer::kDisplayFace, 24.0f);
        makeFormat(m_sectionFormat, Overseer::kDisplayFace, 21.0f);
        makeFormat(m_bodyFormat, Overseer::kBodyFace, 15.0f);
        makeFormat(m_buttonFormat, Overseer::kBodyFace, 15.0f, DWRITE_TEXT_ALIGNMENT_CENTER);
        makeFormat(m_smallFormat, Overseer::kBodyFace, 14.0f, DWRITE_TEXT_ALIGNMENT_TRAILING);
    }

    void EditorWindow::ReleaseRenderResources() noexcept
    {
        m_brush.reset();
        m_renderTarget.reset();
    }

    void EditorWindow::UpdateLayoutMetrics(float /*widthDip*/, float /*heightDip*/)
    {
        m_scrollOffsetDip = std::clamp(m_scrollOffsetDip, 0.0f, m_maxScrollDip);
    }

    void EditorWindow::Render()
    {
        EnsureRenderResources();
        if (!m_renderTarget || !m_brush)
        {
            return;
        }

        const D2D1_SIZE_F size = m_renderTarget->GetSize();
        const float w = size.width;
        const float h = size.height;

        const Overseer::Palette& palette = Overseer::Current();
        const D2D1_COLOR_F bg = D2D1::ColorF(palette.bgVoid);
        const D2D1_COLOR_F cardBg = D2D1::ColorF(palette.bgPanel);
        const D2D1_COLOR_F buttonBg = D2D1::ColorF(palette.bgRaised);
        const D2D1_COLOR_F buttonHover = D2D1::ColorF(palette.lineDim);
        const D2D1_COLOR_F border = D2D1::ColorF(palette.lineDim);
        const D2D1_COLOR_F textPrimary = D2D1::ColorF(palette.fgHot);
        const D2D1_COLOR_F textMuted = D2D1::ColorF(palette.fgMid);
        const D2D1_COLOR_F heading = D2D1::ColorF(palette.fgPrimary);

        m_hitTargets.clear();

        m_renderTarget->BeginDraw();
        m_renderTarget->Clear(bg);

        float y = kMarginDip;
        const float contentW = std::max(100.0f, w - (2.0f * kMarginDip));

        // 1. Top bar: Pick Color + Edit settings.json
        const float btnH = 36.0f;
        const float pickBtnW = 124.0f;
        const float settingsBtnW = 172.0f;
        const D2D1_RECT_F pickRect = D2D1::RectF(kMarginDip, y, kMarginDip + pickBtnW, y + btnH);
        const D2D1_RECT_F settingsRect = D2D1::RectF(kMarginDip + contentW - settingsBtnW, y, kMarginDip + contentW, y + btnH);

        const HitTarget pickTarget{ pickRect, HitKind::PickButton, 0 };
        const HitTarget settingsTarget{ settingsRect, HitKind::SettingsButton, 0 };
        m_hitTargets.push_back(pickTarget);
        m_hitTargets.push_back(settingsTarget);

        const bool pickHovered = m_hoveredTarget.has_value() && m_hoveredTarget->kind == HitKind::PickButton;
        m_brush->SetColor(D2D1::ColorF(pickHovered ? palette.accentHover : palette.accentFill));
        m_renderTarget->FillRoundedRectangle(D2D1::RoundedRect(pickRect, kCornerDip, kCornerDip), m_brush.get());
        m_brush->SetColor(D2D1::ColorF(palette.accentEdge));
        m_renderTarget->DrawRoundedRectangle(D2D1::RoundedRect(pickRect, kCornerDip, kCornerDip), m_brush.get(), 1.0f);
        if (m_buttonFormat)
        {
            m_brush->SetColor(D2D1::ColorF(palette.onAccent));
            m_renderTarget->DrawTextW(L"Pick color", 10, m_buttonFormat.get(), pickRect, m_brush.get());
        }

        const bool settingsHovered = m_hoveredTarget.has_value() && m_hoveredTarget->kind == HitKind::SettingsButton;
        m_brush->SetColor(settingsHovered ? buttonHover : buttonBg);
        m_renderTarget->FillRoundedRectangle(D2D1::RoundedRect(settingsRect, kCornerDip, kCornerDip), m_brush.get());
        m_brush->SetColor(border);
        m_renderTarget->DrawRoundedRectangle(D2D1::RoundedRect(settingsRect, kCornerDip, kCornerDip), m_brush.get(), 1.0f);
        if (m_buttonFormat)
        {
            m_brush->SetColor(textPrimary);
            m_renderTarget->DrawTextW(L"Edit settings.json", 18, m_buttonFormat.get(), settingsRect, m_brush.get());
        }

        y += btnH + 18.0f;

        // 2. History strip
        if (m_sectionFormat)
        {
            m_brush->SetColor(heading);
            m_renderTarget->DrawTextW(L"History", 7, m_sectionFormat.get(), D2D1::RectF(kMarginDip, y, kMarginDip + 120.0f, y + 24.0f), m_brush.get());
        }
        if (m_smallFormat && !m_history.empty())
        {
            m_brush->SetColor(textMuted);
            m_renderTarget->DrawTextW(L"Right-click to remove", 21, m_smallFormat.get(), D2D1::RectF(kMarginDip + 120.0f, y, kMarginDip + contentW, y + 24.0f), m_brush.get());
        }
        y += 30.0f;

        constexpr float swatchSize = 28.0f;
        constexpr float swatchGap = 6.0f;
        const size_t maxPerRow = std::max<size_t>(1, static_cast<size_t>((contentW + swatchGap) / (swatchSize + swatchGap)));

        if (m_history.empty())
        {
            m_brush->SetColor(cardBg);
            const D2D1_RECT_F emptyRect = D2D1::RectF(kMarginDip, y, kMarginDip + contentW, y + swatchSize);
            m_renderTarget->FillRoundedRectangle(D2D1::RoundedRect(emptyRect, kCornerDip, kCornerDip), m_brush.get());
            m_brush->SetColor(border);
            m_renderTarget->DrawRoundedRectangle(D2D1::RoundedRect(emptyRect, kCornerDip, kCornerDip), m_brush.get(), 1.0f);
            if (m_bodyFormat)
            {
                m_brush->SetColor(textMuted);
                m_renderTarget->DrawTextW(L"No colors picked yet", 20, m_bodyFormat.get(), D2D1::RectF(emptyRect.left + 10.0f, emptyRect.top, emptyRect.right, emptyRect.bottom), m_brush.get());
            }
        }
        else
        {
            const size_t visibleCount = std::min(m_history.size(), maxPerRow);
            for (size_t i = 0; i < visibleCount; ++i)
            {
                const float sx = kMarginDip + (static_cast<float>(i) * (swatchSize + swatchGap));
                const D2D1_RECT_F sRect = D2D1::RectF(sx, y, sx + swatchSize, y + swatchSize);
                m_hitTargets.push_back(HitTarget{ sRect, HitKind::HistorySwatch, i });

                m_brush->SetColor(ToD2D(m_history[i]));
                m_renderTarget->FillRoundedRectangle(D2D1::RoundedRect(sRect, kCornerDip, kCornerDip), m_brush.get());

                const bool isSelected = (m_history[i] == m_activeColor);
                const bool isHovered = m_hoveredTarget.has_value() && m_hoveredTarget->kind == HitKind::HistorySwatch && m_hoveredTarget->index == i;
                m_brush->SetColor((isSelected || isHovered) ? textPrimary : border);
                m_renderTarget->DrawRoundedRectangle(D2D1::RoundedRect(sRect, kCornerDip, kCornerDip), m_brush.get(), isSelected ? 2.0f : 1.0f);
            }
        }

        y += swatchSize + 20.0f;

        // 3. Active color preview + shade strip card
        const float previewCardH = 148.0f;
        const D2D1_RECT_F previewCard = D2D1::RectF(kMarginDip, y, kMarginDip + contentW, y + previewCardH);
        m_brush->SetColor(cardBg);
        m_renderTarget->FillRoundedRectangle(D2D1::RoundedRect(previewCard, kCornerDip, kCornerDip), m_brush.get());
        m_brush->SetColor(border);
        m_renderTarget->DrawRoundedRectangle(D2D1::RoundedRect(previewCard, kCornerDip, kCornerDip), m_brush.get(), 1.0f);

        const float pad = 14.0f;
        const float bigSwatchSize = 72.0f;
        const D2D1_RECT_F bigSwatch = D2D1::RectF(previewCard.left + pad, previewCard.top + pad, previewCard.left + pad + bigSwatchSize, previewCard.top + pad + bigSwatchSize);
        m_brush->SetColor(ToD2D(m_activeColor));
        m_renderTarget->FillRoundedRectangle(D2D1::RoundedRect(bigSwatch, kCornerDip, kCornerDip), m_brush.get());
        m_brush->SetColor(border);
        m_renderTarget->DrawRoundedRectangle(D2D1::RoundedRect(bigSwatch, kCornerDip, kCornerDip), m_brush.get(), 1.0f);

        const float infoX = bigSwatch.right + 16.0f;
        const std::wstring colorName = Utf8ToWide(ColorPickerCore::GetColorName(m_activeColor));
        const std::wstring hexLabel = L"#" + ColorPickerCore::FormatColorW(m_activeColor, "%ReX%GrX%BlX");
        const std::wstring rgbLabel = ColorPickerCore::FormatColorW(m_activeColor, "rgb(%Re, %Gr, %Bl)");

        if (m_headingFormat)
        {
            m_brush->SetColor(textPrimary);
            m_renderTarget->DrawTextW(colorName.c_str(), static_cast<UINT32>(colorName.size()), m_headingFormat.get(), D2D1::RectF(infoX, bigSwatch.top + 4.0f, previewCard.right - pad, bigSwatch.top + 32.0f), m_brush.get());
        }
        if (m_bodyFormat)
        {
            m_brush->SetColor(textPrimary);
            m_renderTarget->DrawTextW(hexLabel.c_str(), static_cast<UINT32>(hexLabel.size()), m_bodyFormat.get(), D2D1::RectF(infoX, bigSwatch.top + 34.0f, previewCard.right - pad, bigSwatch.top + 54.0f), m_brush.get());
        }
        if (m_bodyFormat)
        {
            m_brush->SetColor(textMuted);
            m_renderTarget->DrawTextW(rgbLabel.c_str(), static_cast<UINT32>(rgbLabel.size()), m_bodyFormat.get(), D2D1::RectF(infoX, bigSwatch.top + 54.0f, previewCard.right - pad, bigSwatch.top + 74.0f), m_brush.get());
        }

        // 7 clickable shade variations
        const auto shades = ColorPickerCore::GetShadeVariations(m_activeColor, 7);
        const float shadeY = bigSwatch.bottom + 14.0f;
        const float shadeH = 34.0f;
        const float shadeGap = 5.0f;
        const float shadeW = ((contentW - (2.0f * pad)) - (shadeGap * static_cast<float>(shades.size() - 1))) / static_cast<float>(shades.size());

        for (size_t i = 0; i < shades.size(); ++i)
        {
            const float sx = previewCard.left + pad + (static_cast<float>(i) * (shadeW + shadeGap));
            const D2D1_RECT_F sRect = D2D1::RectF(sx, shadeY, sx + shadeW, shadeY + shadeH);
            m_hitTargets.push_back(HitTarget{ sRect, HitKind::ShadeSwatch, i });

            m_brush->SetColor(ToD2D(shades[i]));
            m_renderTarget->FillRoundedRectangle(D2D1::RoundedRect(sRect, kCornerDip, kCornerDip), m_brush.get());

            const bool isCenter = (i == shades.size() / 2);
            const bool isHovered = m_hoveredTarget.has_value() && m_hoveredTarget->kind == HitKind::ShadeSwatch && m_hoveredTarget->index == i;
            if (isCenter || isHovered)
            {
                m_brush->SetColor(ContrastRingColor(shades[i]));
                m_renderTarget->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(sRect.left + 1.5f, sRect.top + 1.5f, sRect.right - 1.5f, sRect.bottom - 1.5f), kCornerDip, kCornerDip), m_brush.get(), isCenter ? 2.0f : 1.5f);
            }
            else
            {
                m_brush->SetColor(border);
                m_renderTarget->DrawRoundedRectangle(D2D1::RoundedRect(sRect, kCornerDip, kCornerDip), m_brush.get(), 1.0f);
            }
        }

        y = previewCard.bottom + 20.0f;

        // 4. Enabled formats list
        if (m_sectionFormat)
        {
            m_brush->SetColor(heading);
            m_renderTarget->DrawTextW(L"Formats", 7, m_sectionFormat.get(), D2D1::RectF(kMarginDip, y, kMarginDip + 120.0f, y + 24.0f), m_brush.get());
        }
        y += 30.0f;

        m_listClipRect = D2D1::RectF(kMarginDip, y, kMarginDip + contentW, std::max(y + 10.0f, h - kMarginDip));
        const float viewportH = m_listClipRect.bottom - m_listClipRect.top;
        const float totalListH = m_visibleFormats.empty()
                                     ? 0.0f
                                     : (static_cast<float>(m_visibleFormats.size()) * kRowHeightDip) +
                                           (static_cast<float>(m_visibleFormats.size() - 1) * kRowGapDip);
        m_maxScrollDip = std::max(0.0f, totalListH - viewportH);
        m_scrollOffsetDip = std::clamp(m_scrollOffsetDip, 0.0f, m_maxScrollDip);

        m_renderTarget->PushAxisAlignedClip(m_listClipRect, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

        if (m_visibleFormats.empty())
        {
            if (m_bodyFormat)
            {
                m_brush->SetColor(textMuted);
                m_renderTarget->DrawTextW(L"No formats are turned on", 24, m_bodyFormat.get(), D2D1::RectF(kMarginDip, y, kMarginDip + contentW, y + 32.0f), m_brush.get());
            }
        }
        else
        {
            float rowY = m_listClipRect.top - m_scrollOffsetDip;
            const float scrollbarSpace = (m_maxScrollDip > 0.0f) ? 10.0f : 0.0f;
            const float rowW = contentW - scrollbarSpace;

            for (size_t i = 0; i < m_visibleFormats.size(); ++i)
            {
                const D2D1_RECT_F rowRect = D2D1::RectF(kMarginDip, rowY, kMarginDip + rowW, rowY + kRowHeightDip);
                if (rowRect.bottom >= m_listClipRect.top && rowRect.top <= m_listClipRect.bottom)
                {
                    m_brush->SetColor(cardBg);
                    m_renderTarget->FillRoundedRectangle(D2D1::RoundedRect(rowRect, kCornerDip, kCornerDip), m_brush.get());
                    m_brush->SetColor(border);
                    m_renderTarget->DrawRoundedRectangle(D2D1::RoundedRect(rowRect, kCornerDip, kCornerDip), m_brush.get(), 1.0f);

                    const std::wstring nameW = Utf8ToWide(m_visibleFormats[i].name);
                    if (m_bodyFormat)
                    {
                        m_brush->SetColor(textMuted);
                        m_renderTarget->DrawTextW(nameW.c_str(), static_cast<UINT32>(nameW.size()), m_bodyFormat.get(), D2D1::RectF(rowRect.left + 12.0f, rowRect.top, rowRect.left + 84.0f, rowRect.bottom), m_brush.get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    }

                    const std::wstring valW = ColorPickerCore::FormatColorW(m_activeColor, m_visibleFormats[i].format);
                    const float copyBtnW = 76.0f;
                    const float copyBtnH = 30.0f;
                    const D2D1_RECT_F copyRect = D2D1::RectF(
                        rowRect.right - 8.0f - copyBtnW,
                        rowRect.top + ((kRowHeightDip - copyBtnH) * 0.5f),
                        rowRect.right - 8.0f,
                        rowRect.top + ((kRowHeightDip + copyBtnH) * 0.5f));

                    if (m_bodyFormat)
                    {
                        m_brush->SetColor(textPrimary);
                        m_renderTarget->DrawTextW(valW.c_str(), static_cast<UINT32>(valW.size()), m_bodyFormat.get(), D2D1::RectF(rowRect.left + 88.0f, rowRect.top, copyRect.left - 8.0f, rowRect.bottom), m_brush.get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                    }

                    // Register hit target clamped to visible clip rect so offscreen rows aren't clickable.
                    D2D1_RECT_F clippedCopyRect = copyRect;
                    clippedCopyRect.top = std::max(clippedCopyRect.top, m_listClipRect.top);
                    clippedCopyRect.bottom = std::min(clippedCopyRect.bottom, m_listClipRect.bottom);
                    if (clippedCopyRect.bottom > clippedCopyRect.top)
                    {
                        m_hitTargets.push_back(HitTarget{ clippedCopyRect, HitKind::CopyButton, i });
                    }

                    const bool isCopied = (m_copiedFormatIndex.has_value() && *m_copiedFormatIndex == i);
                    const bool isHovered = m_hoveredTarget.has_value() && m_hoveredTarget->kind == HitKind::CopyButton && m_hoveredTarget->index == i;
                    m_brush->SetColor(isHovered && !isCopied ? buttonHover : buttonBg);
                    m_renderTarget->FillRoundedRectangle(D2D1::RoundedRect(copyRect, kCornerDip, kCornerDip), m_brush.get());
                    m_brush->SetColor(isCopied ? heading : border);
                    m_renderTarget->DrawRoundedRectangle(D2D1::RoundedRect(copyRect, kCornerDip, kCornerDip), m_brush.get(), 1.0f);
                    if (m_buttonFormat)
                    {
                        const wchar_t* label = isCopied ? L"Copied" : L"Copy";
                        m_brush->SetColor(isCopied ? heading : textPrimary);
                        m_renderTarget->DrawTextW(label, static_cast<UINT32>(wcslen(label)), m_buttonFormat.get(), copyRect, m_brush.get());
                    }
                }

                rowY += kRowHeightDip + kRowGapDip;
            }

            if (m_maxScrollDip > 0.0f && totalListH > 0.0f)
            {
                const float thumbH = std::max(28.0f, (viewportH / totalListH) * viewportH);
                const float scrollFrac = m_scrollOffsetDip / m_maxScrollDip;
                const float thumbY = m_listClipRect.top + (scrollFrac * (viewportH - thumbH));
                const D2D1_RECT_F thumbRect = D2D1::RectF(m_listClipRect.right - 5.0f, thumbY, m_listClipRect.right - 1.0f, thumbY + thumbH);
                m_brush->SetColor(border);
                m_renderTarget->FillRoundedRectangle(D2D1::RoundedRect(thumbRect, 2.0f, 2.0f), m_brush.get());
            }
        }

        m_renderTarget->PopAxisAlignedClip();

        const HRESULT hr = m_renderTarget->EndDraw();
        if (hr == D2DERR_RECREATE_TARGET)
        {
            ReleaseRenderResources();
        }
    }

    std::optional<EditorWindow::HitTarget> EditorWindow::HitTest(float xDip, float yDip) const noexcept
    {
        for (auto it = m_hitTargets.rbegin(); it != m_hitTargets.rend(); ++it)
        {
            if (PointInRect(xDip, yDip, it->rect))
            {
                return *it;
            }
        }
        return std::nullopt;
    }

    void EditorWindow::HandleLeftClick(float xDip, float yDip)
    {
        const auto target = HitTest(xDip, yDip);
        if (!target.has_value())
        {
            return;
        }

        switch (target->kind)
        {
        case HitKind::PickButton:
            if (m_callbacks.onPickColor)
            {
                m_callbacks.onPickColor();
            }
            break;
        case HitKind::SettingsButton:
            OpenSettingsFile();
            break;
        case HitKind::HistorySwatch:
            if (target->index < m_history.size())
            {
                m_activeColor = m_history[target->index];
                m_copiedFormatIndex.reset();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            break;
        case HitKind::ShadeSwatch:
        {
            const auto shades = ColorPickerCore::GetShadeVariations(m_activeColor, 7);
            if (target->index < shades.size())
            {
                m_activeColor = shades[target->index];
                m_copiedFormatIndex.reset();
                InvalidateRect(m_hwnd, nullptr, FALSE);
            }
            break;
        }
        case HitKind::CopyButton:
            CopyFormatAt(target->index);
            break;
        }
    }

    void EditorWindow::HandleRightClick(float xDip, float yDip)
    {
        const auto target = HitTest(xDip, yDip);
        if (target.has_value() && target->kind == HitKind::HistorySwatch && target->index < m_history.size())
        {
            if (m_callbacks.onRemoveHistory)
            {
                m_callbacks.onRemoveHistory(target->index);
            }
        }
    }

    void EditorWindow::HandleMouseMove(float xDip, float yDip)
    {
        if (!m_trackingMouse && m_hwnd != nullptr)
        {
            TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, m_hwnd, 0 };
            TrackMouseEvent(&tme);
            m_trackingMouse = true;
        }

        const auto hit = HitTest(xDip, yDip);
        const bool changed = (hit.has_value() != m_hoveredTarget.has_value()) ||
                             (hit.has_value() && (hit->kind != m_hoveredTarget->kind || hit->index != m_hoveredTarget->index));
        if (changed)
        {
            m_hoveredTarget = hit;
            SetCursor(LoadCursorW(nullptr, hit.has_value() ? IDC_HAND : IDC_ARROW));
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
    }

    void EditorWindow::HandleMouseWheel(int delta)
    {
        if (m_maxScrollDip <= 0.0f)
        {
            return;
        }
        const float step = (static_cast<float>(delta) / 120.0f) * 36.0f;
        const float next = std::clamp(m_scrollOffsetDip - step, 0.0f, m_maxScrollDip);
        if (next != m_scrollOffsetDip)
        {
            m_scrollOffsetDip = next;
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
    }

    void EditorWindow::OpenSettingsFile() noexcept
    {
        if (m_settingsPath.empty())
        {
            return;
        }
        ShellExecuteW(m_hwnd, L"open", m_settingsPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }

    void EditorWindow::CopyFormatAt(size_t visibleIndex)
    {
        if (visibleIndex >= m_visibleFormats.size())
        {
            return;
        }

        const std::wstring text = ColorPickerCore::FormatColorW(m_activeColor, m_visibleFormats[visibleIndex].format);
        if (CopyTextToClipboard(m_hwnd, text))
        {
            m_copiedFormatIndex = visibleIndex;
            SetTimer(m_hwnd, kCopiedTimerId, 1200, nullptr);
            InvalidateRect(m_hwnd, nullptr, FALSE);
        }
    }

    LRESULT CALLBACK EditorWindow::WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
    {
        EditorWindow* self = reinterpret_cast<EditorWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (msg == WM_NCCREATE)
        {
            const auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            self = static_cast<EditorWindow*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }

        if (self == nullptr)
        {
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }

        if (Overseer::OnWindowMessage(hwnd, msg, wParam))
        {
            InvalidateRect(hwnd, nullptr, FALSE);
        }

        switch (msg)
        {
        case WM_GETMINMAXINFO:
        {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
            mmi->ptMinTrackSize.x = DipToPx(kMinWidthDip, self->m_dpi);
            mmi->ptMinTrackSize.y = DipToPx(kMinHeightDip, self->m_dpi);
            return 0;
        }
        case WM_SIZE:
            if (self->m_renderTarget)
            {
                const UINT width = LOWORD(lParam);
                const UINT height = HIWORD(lParam);
                self->m_renderTarget->Resize(D2D1::SizeU(std::max<UINT>(1, width), std::max<UINT>(1, height)));
            }
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_DPICHANGED:
        {
            self->m_dpi = HIWORD(wParam);
            const auto* suggested = reinterpret_cast<const RECT*>(lParam);
            SetWindowPos(
                hwnd,
                nullptr,
                suggested->left,
                suggested->top,
                suggested->right - suggested->left,
                suggested->bottom - suggested->top,
                SWP_NOZORDER | SWP_NOACTIVATE);
            if (self->m_renderTarget)
            {
                self->m_renderTarget->SetDpi(static_cast<float>(self->m_dpi), static_cast<float>(self->m_dpi));
            }
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_PAINT:
        {
            PAINTSTRUCT ps{};
            BeginPaint(hwnd, &ps);
            self->Render();
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_KEYDOWN:
            if (wParam == VK_ESCAPE)
            {
                PostMessageW(hwnd, WM_CLOSE, 0, 0);
                return 0;
            }
            if (wParam == VK_RETURN && self->m_callbacks.onPickColor)
            {
                self->m_callbacks.onPickColor();
                return 0;
            }
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        case WM_LBUTTONDOWN:
            self->HandleLeftClick(PxToDip(GET_X_LPARAM(lParam), self->m_dpi), PxToDip(GET_Y_LPARAM(lParam), self->m_dpi));
            return 0;
        case WM_RBUTTONDOWN:
            self->HandleRightClick(PxToDip(GET_X_LPARAM(lParam), self->m_dpi), PxToDip(GET_Y_LPARAM(lParam), self->m_dpi));
            return 0;
        case WM_MOUSEMOVE:
            self->HandleMouseMove(PxToDip(GET_X_LPARAM(lParam), self->m_dpi), PxToDip(GET_Y_LPARAM(lParam), self->m_dpi));
            return 0;
        case WM_MOUSELEAVE:
            self->m_trackingMouse = false;
            if (self->m_hoveredTarget.has_value())
            {
                self->m_hoveredTarget.reset();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_MOUSEWHEEL:
            self->HandleMouseWheel(GET_WHEEL_DELTA_WPARAM(wParam));
            return 0;
        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT && self->m_hoveredTarget.has_value())
            {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        case WM_TIMER:
            if (wParam == kCopiedTimerId)
            {
                KillTimer(hwnd, kCopiedTimerId);
                self->m_copiedFormatIndex.reset();
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (wParam == kSettingsDebounceTimerId)
            {
                KillTimer(hwnd, kSettingsDebounceTimerId);
                if (self->m_callbacks.onSettingsFileChanged)
                {
                    self->m_callbacks.onSettingsFileChanged();
                }
                return 0;
            }
            return 0;
        case WM_APP_ACTIVATE:
            if (self->m_callbacks.onActivateRequested)
            {
                self->m_callbacks.onActivateRequested();
            }
            return 0;
        case WM_APP_SETTINGS_CHANGED:
            SetTimer(hwnd, kSettingsDebounceTimerId, 150, nullptr);
            return 0;
        case WM_APP_EXIT:
            if (self->m_callbacks.onExitRequested)
            {
                self->m_callbacks.onExitRequested();
            }
            PostQuitMessage(0);
            return 0;
        case WM_CLOSE:
            // Stay resident hidden when editor window closes.
            ShowWindow(hwnd, SW_HIDE);
            return 0;
        case WM_DESTROY:
            KillTimer(hwnd, kCopiedTimerId);
            KillTimer(hwnd, kSettingsDebounceTimerId);
            self->ReleaseRenderResources();
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }
    }
}
