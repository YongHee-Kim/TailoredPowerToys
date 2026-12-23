#include "pch.h"

#include "Views/Views.h"
#include "App.h"
#include "PanelLayout.h"
#include "Theme.h"

namespace SettingsGui::Views
{
    void RenderToastOverlay(AppState& state)
    {
        if (state.toastText.empty())
        {
            return;
        }
        const int64_t nowMs = App::SteadyNowMs();
        if (nowMs >= state.toastExpireMs)
        {
            state.toastText.clear();
            return;
        }

        const auto& p = Theme::GetOverseerPalette();
        const float scale = state.GetDpiScale();
        const ImGuiViewport* viewport = ImGui::GetMainViewport();

        float alpha = 1.0f;
        const int64_t remainingMs = state.toastExpireMs - nowMs;
        if (state.animationsEnabled && remainingMs < 300)
        {
            alpha = std::clamp(static_cast<float>(remainingMs) / 300.0f, 0.0f, 1.0f);
        }

        ImFont* font = state.fonts.Body();
        const float fontSize = ImGui::GetFontSize();
        const ImVec2 ts = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, state.toastText.c_str());
        const float padX = 14.0f * scale;
        const float padY = 8.0f * scale;
        const float boxW = ts.x + padX * 2.0f;
        const float boxH = ts.y + padY * 2.0f;

        // Above the footer, so it does not cover the reset button.
        const ImVec2 bMax(
            viewport->Pos.x + viewport->Size.x - 18.0f * scale,
            viewport->Pos.y + viewport->Size.y - (Panel::kFooterHeight + 14.0f) * scale);
        const ImVec2 bMin(bMax.x - boxW, bMax.y - boxH);

        ImDrawList* fg = ImGui::GetForegroundDrawList();
        const ImVec4 borderCol = state.toastIsError ? p.stateError : p.fgPrimary;
        fg->AddRectFilled(bMin, bMax, Theme::ToU32(p.bgPanel, 0.96f * alpha), 2.0f * scale);
        fg->AddRect(bMin, bMax, Theme::ToU32(borderCol, alpha), 2.0f * scale, 0, 1.5f * scale);
        fg->AddText(
            font,
            fontSize,
            ImVec2(std::floor(bMin.x + padX), std::floor(bMin.y + padY)),
            Theme::ToU32(state.toastIsError ? p.stateError : p.fgHot, alpha),
            state.toastText.c_str());
    }

    void RenderBootSplashOverlay(AppState& state)
    {
        if (!state.bootSplashActive)
        {
            return;
        }

        constexpr int64_t kSplashDurationMs = 600;
        const int64_t elapsed = App::SteadyNowMs() - state.bootSplashStartMs;
        if (elapsed >= kSplashDurationMs || ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsKeyPressed(ImGuiKey_Escape) || ImGui::IsKeyPressed(ImGuiKey_Space) || ImGui::IsKeyPressed(ImGuiKey_Enter))
        {
            state.bootSplashActive = false;
            state.RequestFrames();
            return;
        }

        const auto& p = Theme::GetOverseerPalette();
        const float scale = state.GetDpiScale();
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        const ImVec2 vMin = viewport->Pos;
        const ImVec2 vMax(vMin.x + viewport->Size.x, vMin.y + viewport->Size.y);
        const ImVec2 center = viewport->GetCenter();

        const float progress = std::clamp(static_cast<float>(elapsed) / static_cast<float>(kSplashDurationMs), 0.0f, 1.0f);
        const float fadeOut = (elapsed > kSplashDurationMs - 150) ? std::clamp(static_cast<float>(kSplashDurationMs - elapsed) / 150.0f, 0.0f, 1.0f) : 1.0f;

        ImDrawList* fg = ImGui::GetForegroundDrawList();
        fg->AddRectFilled(vMin, vMax, Theme::ToU32(p.bgVoid, fadeOut));

        ImFont* disp = state.fonts.Display();
        const float titleSize = AppFonts::kDisplayBaseSize * scale * 1.4f;
        const char* titleText = state.Tr("splash.title");
        const ImVec2 titleSz = disp->CalcTextSizeA(titleSize, FLT_MAX, 0.0f, titleText);
        fg->AddText(
            disp,
            titleSize,
            ImVec2(std::floor(center.x - titleSz.x * 0.5f), std::floor(center.y - 36.0f * scale)),
            Theme::ToU32(p.fgPrimary, fadeOut),
            titleText);

        ImFont* body = state.fonts.Body();
        const float subSize = ImGui::GetFontSize();
        const char* subText = state.Tr("splash.subtitle");
        const ImVec2 subSz = body->CalcTextSizeA(subSize, FLT_MAX, 0.0f, subText);
        fg->AddText(
            body,
            subSize,
            ImVec2(std::floor(center.x - subSz.x * 0.5f), std::floor(center.y + 4.0f * scale)),
            Theme::ToU32(p.fgMid, fadeOut),
            subText);

        const float barW = 280.0f * scale;
        const float barH = 6.0f * scale;
        const ImVec2 barMin(std::floor(center.x - barW * 0.5f), std::floor(center.y + 32.0f * scale));
        const ImVec2 barMax(barMin.x + barW, barMin.y + barH);
        fg->AddRect(barMin, barMax, Theme::ToU32(p.lineDim, fadeOut), 0.0f, 0, 1.0f * scale);
        fg->AddRectFilled(barMin, ImVec2(barMin.x + barW * progress, barMax.y), Theme::ToU32(p.fgPrimary, fadeOut));
    }
}
