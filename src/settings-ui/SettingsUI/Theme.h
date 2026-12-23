#pragma once

#include <windows.h>
#include <imgui.h>

#include <common/Themes/overseer.h>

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

    ImU32 ToU32(const ImVec4& color) noexcept;
    ImU32 ToU32(const ImVec4& color, float alpha) noexcept;
    ImU32 HexColorU32(uint32_t rgb, float alpha = 1.0f) noexcept;

    // The colours of the current scheme, dark or light. The values are in common/Themes/overseer.h.
    struct OverseerPalette
    {
        ImVec4 bgVoid;
        ImVec4 bgPanel;
        ImVec4 bgRaised;
        ImVec4 lineDim;
        ImVec4 fgMid;
        ImVec4 fgPrimary;
        ImVec4 fgHot;
        ImVec4 accentFill;
        ImVec4 accentHover;
        ImVec4 onAccent;
        ImVec4 accentEdge;
        ImVec4 stateWarn;
        ImVec4 stateError;
        ImVec4 scrim;
        float offAlpha = 1.0f;
        bool light = false;
    };

    constexpr OverseerPalette MakePalette(const Overseer::Palette& p) noexcept
    {
        return OverseerPalette{
            .bgVoid = HexColor(p.bgVoid),
            .bgPanel = HexColor(p.bgPanel),
            .bgRaised = HexColor(p.bgRaised),
            .lineDim = HexColor(p.lineDim),
            .fgMid = HexColor(p.fgMid),
            .fgPrimary = HexColor(p.fgPrimary),
            .fgHot = HexColor(p.fgHot),
            .accentFill = HexColor(p.accentFill),
            .accentHover = HexColor(p.accentHover),
            .onAccent = HexColor(p.onAccent),
            .accentEdge = HexColor(p.accentEdge),
            .stateWarn = HexColor(p.stateWarn),
            .stateError = HexColor(p.stateError),
            .scrim = HexColor(p.scrim, p.scrimAlpha),
            .offAlpha = p.offAlpha,
            .light = p.light,
        };
    }

    const OverseerPalette& GetOverseerPalette();

    // Not between ImGui::NewFrame and ImGui::Render. Call it again after the scale or the colours changed.
    void ApplyOverseerStyle(float dpiScale);
    void ApplyOverseerWindowChrome(HWND hwnd);

    // Call it for every message of the window. When it returns true, apply the style again and draw.
    bool OnWindowMessage(HWND hwnd, UINT message, WPARAM wParam);
}
