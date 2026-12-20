#pragma once

#include "ColorFormatEngine.h"
#include "ColorPickerSettings.h"

#include <d2d1.h>
#include <dwrite.h>
#include <wil/com.h>

#include <filesystem>
#include <functional>
#include <vector>

namespace ColorPickerUI
{
    class EditorWindow
    {
    public:
        static constexpr UINT WM_APP_ACTIVATE = WM_APP + 1;
        static constexpr UINT WM_APP_EXIT = WM_APP + 2;
        static constexpr UINT WM_APP_SETTINGS_CHANGED = WM_APP + 3;

        struct Callbacks
        {
            std::function<void()> onPickColor;
            std::function<void()> onActivateRequested;
            std::function<void()> onSettingsFileChanged;
            std::function<void(size_t index)> onRemoveHistory;
            std::function<void()> onExitRequested;
        };

        EditorWindow(
            HINSTANCE instance,
            ID2D1Factory* d2dFactory,
            IDWriteFactory* dwriteFactory,
            std::filesystem::path settingsPath,
            Callbacks callbacks);
        ~EditorWindow();

        EditorWindow(const EditorWindow&) = delete;
        EditorWindow& operator=(const EditorWindow&) = delete;

        bool Create();
        HWND GetHwnd() const noexcept { return m_hwnd; }

        void ShowWithColor(ColorPickerCore::RgbColor color);
        void ShowWindowIfNeeded();
        void SetState(
            const ColorPickerCore::ColorPickerSettings& settings,
            const std::vector<ColorPickerCore::RgbColor>& history);

    private:
        enum class HitKind
        {
            PickButton,
            SettingsButton,
            HistorySwatch,
            ShadeSwatch,
            CopyButton,
        };

        struct HitTarget
        {
            D2D1_RECT_F rect{};
            HitKind kind = HitKind::PickButton;
            size_t index = 0;

            bool operator==(const HitTarget&) const = default;
        };

        static constexpr UINT_PTR kCopiedTimerId = 1;
        static constexpr UINT_PTR kSettingsDebounceTimerId = 2;

        static LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

        void ApplyThemeAttributes() noexcept;
        void EnsureRenderResources();
        void ReleaseRenderResources() noexcept;
        void UpdateLayoutMetrics(float widthDip, float heightDip);
        void Render();
        void HandleLeftClick(float xDip, float yDip);
        void HandleRightClick(float xDip, float yDip);
        void HandleMouseMove(float xDip, float yDip);
        void HandleMouseWheel(int delta);
        std::optional<HitTarget> HitTest(float xDip, float yDip) const noexcept;
        void OpenSettingsFile() noexcept;
        void CopyFormatAt(size_t visibleIndex);
        void RebuildVisibleFormats();

        HINSTANCE m_instance = nullptr;
        ID2D1Factory* m_d2dFactory = nullptr;
        IDWriteFactory* m_dwriteFactory = nullptr;
        std::filesystem::path m_settingsPath;
        Callbacks m_callbacks;

        HWND m_hwnd = nullptr;
        UINT m_dpi = 96;
        bool m_isDark = true;
        bool m_trackingMouse = false;

        ColorPickerCore::ColorPickerSettings m_settings{};
        std::vector<ColorPickerCore::RgbColor> m_history;
        std::vector<ColorPickerCore::ColorFormatConfig> m_visibleFormats;
        ColorPickerCore::RgbColor m_activeColor{ 52, 152, 219, 255 };

        float m_scrollOffsetDip = 0.0f;
        float m_maxScrollDip = 0.0f;
        D2D1_RECT_F m_listClipRect{};

        std::vector<HitTarget> m_hitTargets;
        std::optional<HitTarget> m_hoveredTarget;
        std::optional<size_t> m_copiedFormatIndex;

        wil::com_ptr<ID2D1HwndRenderTarget> m_renderTarget;
        wil::com_ptr<ID2D1SolidColorBrush> m_brush;
        wil::com_ptr<IDWriteTextFormat> m_headingFormat;
        wil::com_ptr<IDWriteTextFormat> m_sectionFormat;
        wil::com_ptr<IDWriteTextFormat> m_bodyFormat;
        wil::com_ptr<IDWriteTextFormat> m_monoFormat;
        wil::com_ptr<IDWriteTextFormat> m_buttonFormat;
        wil::com_ptr<IDWriteTextFormat> m_badgeFormat;
        wil::com_ptr<IDWriteTextFormat> m_smallFormat;
    };
}
