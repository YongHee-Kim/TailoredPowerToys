#include "pch.h"

#include "Theme.h"

namespace SettingsGui::Theme
{
    namespace
    {
        constexpr OverseerPalette kOverseer{};

        constexpr DWORD kDwmwaUseImmersiveDarkMode = 20;
        constexpr DWORD kDwmwaWindowCornerPreference = 33;
        constexpr DWORD kDwmwaBorderColor = 34;
        constexpr DWORD kDwmwaCaptionColor = 35;

        ImVec4 Blend(const ImVec4& a, const ImVec4& b, float t) noexcept
        {
            return ImVec4(
                a.x + (b.x - a.x) * t,
                a.y + (b.y - a.y) * t,
                a.z + (b.z - a.z) * t,
                a.w + (b.w - a.w) * t);
        }
    }

    ImU32 ToU32(const ImVec4& color) noexcept
    {
        return ImGui::ColorConvertFloat4ToU32(color);
    }

    ImU32 ToU32(const ImVec4& color, float alpha) noexcept
    {
        return ImGui::ColorConvertFloat4ToU32(WithAlpha(color, alpha));
    }

    ImU32 HexColorU32(uint32_t rgb, float alpha) noexcept
    {
        return ImGui::ColorConvertFloat4ToU32(HexColor(rgb, alpha));
    }

    const OverseerPalette& GetOverseerPalette() noexcept
    {
        return kOverseer;
    }

    void ApplyOverseerStyle(float dpiScale)
    {
        const OverseerPalette& p = GetOverseerPalette();
        const ImVec4 raisedHover = Blend(p.bgRaised, p.lineDim, 0.45f);
        const ImVec4 raisedActive = Blend(p.bgRaised, p.fgPrimary, 0.25f);

        ImGuiStyle style;
        ImGui::StyleColorsDark(&style);

        style.WindowBorderSize = 0.0f;
        style.WindowRounding = 0.0f;
        style.ChildRounding = 2.0f;
        style.ChildBorderSize = 1.0f;
        style.FrameRounding = 2.0f;
        style.FrameBorderSize = 1.0f;
        style.PopupRounding = 2.0f;
        style.PopupBorderSize = 1.0f;
        style.GrabRounding = 1.0f;
        style.ScrollbarRounding = 1.0f;
        style.ScrollbarSize = 12.0f;
        style.TabRounding = 2.0f;
        style.WindowPadding = ImVec2(10.0f, 10.0f);
        style.FramePadding = ImVec2(8.0f, 5.0f);
        style.ItemSpacing = ImVec2(8.0f, 8.0f);
        style.ItemInnerSpacing = ImVec2(6.0f, 4.0f);

        ImVec4* colors = style.Colors;
        colors[ImGuiCol_Text] = p.fgHot;
        colors[ImGuiCol_TextDisabled] = WithAlpha(p.fgMid, 0.55f);
        colors[ImGuiCol_WindowBg] = p.bgVoid;
        colors[ImGuiCol_ChildBg] = p.bgPanel;
        colors[ImGuiCol_PopupBg] = p.bgPanel;
        colors[ImGuiCol_Border] = p.lineDim;
        colors[ImGuiCol_BorderShadow] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);

        colors[ImGuiCol_FrameBg] = p.bgRaised;
        colors[ImGuiCol_FrameBgHovered] = raisedHover;
        colors[ImGuiCol_FrameBgActive] = raisedActive;

        colors[ImGuiCol_TitleBg] = p.bgVoid;
        colors[ImGuiCol_TitleBgActive] = p.bgPanel;
        colors[ImGuiCol_TitleBgCollapsed] = p.bgVoid;
        colors[ImGuiCol_MenuBarBg] = p.bgVoid;

        colors[ImGuiCol_ScrollbarBg] = p.bgVoid;
        colors[ImGuiCol_ScrollbarGrab] = p.lineDim;
        colors[ImGuiCol_ScrollbarGrabHovered] = p.fgMid;
        colors[ImGuiCol_ScrollbarGrabActive] = p.fgPrimary;

        colors[ImGuiCol_CheckMark] = p.fgPrimary;
        colors[ImGuiCol_SliderGrab] = p.fgPrimary;
        colors[ImGuiCol_SliderGrabActive] = p.fgHot;

        colors[ImGuiCol_Button] = p.bgRaised;
        colors[ImGuiCol_ButtonHovered] = raisedHover;
        colors[ImGuiCol_ButtonActive] = WithAlpha(p.fgPrimary, 0.35f);

        colors[ImGuiCol_Header] = WithAlpha(p.fgPrimary, 0.16f);
        colors[ImGuiCol_HeaderHovered] = WithAlpha(p.fgPrimary, 0.24f);
        colors[ImGuiCol_HeaderActive] = WithAlpha(p.fgPrimary, 0.34f);

        colors[ImGuiCol_Separator] = p.lineDim;
        colors[ImGuiCol_SeparatorHovered] = p.fgPrimary;
        colors[ImGuiCol_SeparatorActive] = p.fgHot;

        colors[ImGuiCol_ResizeGrip] = WithAlpha(p.lineDim, 0.45f);
        colors[ImGuiCol_ResizeGripHovered] = WithAlpha(p.fgPrimary, 0.70f);
        colors[ImGuiCol_ResizeGripActive] = p.fgPrimary;

        colors[ImGuiCol_TextSelectedBg] = WithAlpha(p.fgPrimary, 0.30f);
        colors[ImGuiCol_DragDropTarget] = p.fgHot;
        colors[ImGuiCol_NavCursor] = p.fgHot;
        colors[ImGuiCol_NavWindowingHighlight] = p.fgHot;
        colors[ImGuiCol_NavWindowingDimBg] = WithAlpha(p.bgVoid, 0.55f);
        colors[ImGuiCol_ModalWindowDimBg] = WithAlpha(p.bgVoid, 0.72f);

        style.ScaleAllSizes(dpiScale);
        style.FontScaleDpi = dpiScale;
        ImGui::GetStyle() = style;
    }

    void ApplyOverseerWindowChrome(HWND hwnd) noexcept
    {
        if (hwnd == nullptr)
        {
            return;
        }

        const OverseerPalette& p = GetOverseerPalette();
        const BOOL darkMode = TRUE;
        DwmSetWindowAttribute(hwnd, kDwmwaUseImmersiveDarkMode, &darkMode, sizeof(darkMode));

        const DWM_WINDOW_CORNER_PREFERENCE cornerPreference = DWMWCP_ROUND;
        DwmSetWindowAttribute(hwnd, kDwmwaWindowCornerPreference, &cornerPreference, sizeof(cornerPreference));

        const COLORREF borderColor = p.borderColorRef;
        DwmSetWindowAttribute(hwnd, kDwmwaBorderColor, &borderColor, sizeof(borderColor));

        const COLORREF captionColor = p.captionColorRef;
        DwmSetWindowAttribute(hwnd, kDwmwaCaptionColor, &captionColor, sizeof(captionColor));
    }
}
