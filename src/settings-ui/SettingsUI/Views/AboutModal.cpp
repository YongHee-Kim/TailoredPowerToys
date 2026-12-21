#include "pch.h"

#include "Views/Views.h"
#include "App.h"
#include "Theme.h"

namespace SettingsGui::Views
{
    void RenderAboutModal(AppState& state)
    {
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        const auto& p = Theme::GetOverseerPalette();
        const float scale = state.GetDpiScale();

        if (state.requestOpenAbout)
        {
            ImGui::OpenPopup("About Tailored PowerToys");
            state.requestOpenAbout = false;
            state.RequestFrames();
        }

        const ImVec2 center = viewport->GetCenter();
        ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(500.0f * scale, 0.0f), ImGuiCond_Appearing);

        constexpr ImGuiWindowFlags kModalFlags =
            ImGuiWindowFlags_AlwaysAutoResize |
            ImGuiWindowFlags_NoSavedSettings |
            ImGuiWindowFlags_NoCollapse;

        const bool open = ImGui::BeginPopupModal("About Tailored PowerToys", nullptr, kModalFlags);
        state.aboutOpen = open;
        if (!open)
        {
            return;
        }

        // Brand header in VT323 display font.
        ImGui::PushFont(state.fonts.Display());
        ImGui::PushStyleColor(ImGuiCol_Text, p.fgPrimary);
        ImGui::TextUnformatted("TAILOR-TEC INDUSTRIES");
        ImGui::PopStyleColor();
        ImGui::PopFont();

        ImGui::PushStyleColor(ImGuiCol_Text, p.fgMid);
        ImGui::TextUnformatted("UNIFIED UTILITY TERMINAL — OVERSEER EDITION");
        ImGui::PopStyleColor();

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        const int builtCount = CountBuiltModules(state.slots);

        ImGui::PushStyleColor(ImGuiCol_Text, p.fgHot);
        ImGui::Text("VERSION:   %s", state.productVersionUtf8.c_str());
        ImGui::Text("TARGET:    Windows 11 (x64 / ARM64) — Pure Native C++23");
        ImGui::Text("MODULES:   %d / %d INSTALLED", builtCount, kModuleCount);
        ImGui::PopStyleColor();

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        ImGui::PushStyleColor(ImGuiCol_Text, p.fgMid);
        ImGui::TextWrapped("UI: Dear ImGui %s (MIT License)", ImGui::GetVersion());
        ImGui::TextWrapped("Fonts: Share Tech Mono & VT323 — SIL Open Font License 1.1");
        ImGui::TextWrapped("Audio: Shared XAudio2 procedural synthesizer (zero audio asset files)");
        ImGui::PopStyleColor();

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        const float buttonW = 140.0f * scale;
        const float availW = ImGui::GetContentRegionAvail().x;
        if (availW > buttonW)
        {
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (availW - buttonW) * 0.5f);
        }

        ImGui::PushStyleColor(ImGuiCol_Button, p.fgPrimary);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, p.fgHot);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, p.fgPrimary);
        ImGui::PushStyleColor(ImGuiCol_Text, p.bgVoid);
        if (ImGui::Button("[ CLOSE ]", ImVec2(buttonW, 0.0f)) || ImGui::IsKeyPressed(ImGuiKey_Escape))
        {
            ImGui::CloseCurrentPopup();
            state.aboutOpen = false;
            state.RequestFrames();
        }
        ImGui::PopStyleColor(4);

        ImGui::EndPopup();
    }
}
