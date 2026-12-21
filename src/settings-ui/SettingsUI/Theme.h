#pragma once

#include <windows.h>
#include <imgui.h>

#include <cstdint>

namespace SettingsGui::Theme
{
    constexpr ImVec4 HexColor(uint32_t rgb, float alpha = 1.0f) noexcept
    {
        return ImVec4(
            static_cast<float>((rgb >> 16) & 0xFFU) / 255.0f,
            static_cast<float>((rgb >> 8) & 0xFFU) / 255.0f,
            static_cast<float>(rgb & 0xFFU) / 255.0f,
            alpha);
    }

    constexpr ImVec4 WithAlpha(const ImVec4& color, float alpha) noexcept
    {
        return ImVec4(color.x, color.y, color.z, alpha);
    }

    constexpr COLORREF HexToColorRef(uint32_t rgb) noexcept
    {
        return RGB(
            static_cast<BYTE>((rgb >> 16) & 0xFFU),
            static_cast<BYTE>((rgb >> 8) & 0xFFU),
            static_cast<BYTE>(rgb & 0xFFU));
    }

    ImU32 ToU32(const ImVec4& color) noexcept;
    ImU32 ToU32(const ImVec4& color, float alpha) noexcept;
    ImU32 HexColorU32(uint32_t rgb, float alpha = 1.0f) noexcept;

    struct OverseerPalette
    {
        // Locked Overseer palette (dark only, no scanlines, no switcher).
        static constexpr uint32_t kBgVoidHex     = 0x08111FU;
        static constexpr uint32_t kBgPanelHex    = 0x0E1B30U;
        static constexpr uint32_t kBgRaisedHex   = 0x152742U;
        static constexpr uint32_t kLineDimHex    = 0x2C4A78U;
        static constexpr uint32_t kFgMidHex      = 0x8FA8CCU;
        static constexpr uint32_t kFgPrimaryHex  = 0xF5C518U;
        static constexpr uint32_t kFgHotHex      = 0xFFF1B0U;
        static constexpr uint32_t kStateWarnHex  = 0xFF9F43U;
        static constexpr uint32_t kStateErrorHex = 0xFF5A4DU;

        ImVec4 bgVoid     = HexColor(kBgVoidHex);
        ImVec4 bgPanel    = HexColor(kBgPanelHex);
        ImVec4 bgRaised   = HexColor(kBgRaisedHex);
        ImVec4 lineDim    = HexColor(kLineDimHex);
        ImVec4 fgMid      = HexColor(kFgMidHex);
        ImVec4 fgPrimary  = HexColor(kFgPrimaryHex);
        ImVec4 fgHot      = HexColor(kFgHotHex);
        ImVec4 stateWarn  = HexColor(kStateWarnHex);
        ImVec4 stateError = HexColor(kStateErrorHex);

        COLORREF borderColorRef  = HexToColorRef(kLineDimHex);
        COLORREF captionColorRef = HexToColorRef(kBgVoidHex);
    };

    const OverseerPalette& GetOverseerPalette() noexcept;

    void ApplyOverseerStyle(float dpiScale);
    void ApplyOverseerWindowChrome(HWND hwnd) noexcept;
}
