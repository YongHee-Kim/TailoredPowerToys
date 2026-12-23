#pragma once

#include "ColorFormatEngine.h"
#include "ColorPickerSettings.h"

#include <d2d1.h>
#include <dwrite.h>
#include <wil/com.h>

#include <array>
#include <functional>
#include <vector>

namespace ColorPickerUI
{
    class PickerOverlay
    {
    public:
        using CompletionCallback = std::function<void(ColorPickerCore::ClickAction, ColorPickerCore::RgbColor)>;

        PickerOverlay(
            HINSTANCE instance,
            ID2D1Factory* d2dFactory,
            IDWriteFactory* dwriteFactory,
            CompletionCallback onComplete);
        ~PickerOverlay();

        PickerOverlay(const PickerOverlay&) = delete;
        PickerOverlay& operator=(const PickerOverlay&) = delete;

        bool IsActive() const noexcept { return m_active; }
        bool Start(const ColorPickerCore::ColorPickerSettings& settings);
        void Stop() noexcept;
        void UpdateSettings(const ColorPickerCore::ColorPickerSettings& settings);

        static void EmergencyRestore() noexcept;

    private:
        static constexpr UINT WM_PICKER_MOVE = WM_APP + 10;
        static constexpr UINT WM_PICKER_WHEEL = WM_APP + 11;
        static constexpr UINT WM_PICKER_CLICK = WM_APP + 12;
        static constexpr UINT WM_PICKER_CANCEL = WM_APP + 13;

        static LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
        static LRESULT CALLBACK MouseHookProc(int nCode, WPARAM wParam, LPARAM lParam);
        static LRESULT CALLBACK KeyboardHookProc(int nCode, WPARAM wParam, LPARAM lParam);

        bool EnsureWindowCreated();
        void EnsureRenderResources();
        void ReleaseRenderResources() noexcept;
        void InstallHooks() noexcept;
        void UninstallHooks() noexcept;
        void ApplyCustomCursor() noexcept;
        void RestoreSystemCursors() noexcept;

        void HandleCursorMove() noexcept;
        void HandleWheel(int delta) noexcept;
        void HandleClick(int buttonIndex) noexcept;
        void CaptureScreenAround(POINT cursor) noexcept;
        void RepositionNearCursor(POINT cursor) noexcept;
        void Render() noexcept;

        HINSTANCE m_instance = nullptr;
        ID2D1Factory* m_d2dFactory = nullptr;
        IDWriteFactory* m_dwriteFactory = nullptr;
        CompletionCallback m_onComplete;

        HWND m_hwnd = nullptr;
        UINT m_dpi = 96;
        bool m_active = false;
        ColorPickerCore::ColorPickerSettings m_settings{};

        static constexpr std::array<int, 4> kZoomLevels{ 1, 2, 4, 8 };
        static constexpr std::array<int, 4> kSampleCounts{ 161, 81, 41, 21 };
        size_t m_zoomIndex = 2; // default 4x

        POINT m_lastCursor{};
        ColorPickerCore::RgbColor m_currentColor{};
        int m_capturedSampleSize = 0;
        std::vector<uint32_t> m_capturePixels;

        wil::com_ptr<ID2D1HwndRenderTarget> m_renderTarget;
        wil::com_ptr<ID2D1Bitmap> m_captureBitmap;
        wil::com_ptr<ID2D1SolidColorBrush> m_brush;
        wil::com_ptr<IDWriteFontCollection> m_fonts;
        wil::com_ptr<IDWriteTextFormat> m_valueTextFormat;
        wil::com_ptr<IDWriteTextFormat> m_badgeTextFormat;
        wil::com_ptr<IDWriteTextFormat> m_nameTextFormat;
    };
}
