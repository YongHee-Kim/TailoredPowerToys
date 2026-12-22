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
        const auto& i18n = state.i18n;
        const std::string modalId = i18n.Label("about.modal_title", "AboutModal");

        if (state.requestOpenAbout)
        {
            ImGui::OpenPopup(modalId.c_str());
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

        const bool open = ImGui::BeginPopupModal(modalId.c_str(), nullptr, kModalFlags);
        state.aboutOpen = open;
        if (!open)
        {
            return;
        }

        // Brand header in VT323 display font.
        ImGui::PushFont(state.fonts.Display());
        ImGui::PushStyleColor(ImGuiCol_Text, p.fgPrimary);
        ImGui::TextUnformatted(i18n.Get("about.brand"));
        ImGui::PopStyleColor();
        ImGui::PopFont();

        ImGui::PushStyleColor(ImGuiCol_Text, p.fgMid);
        ImGui::TextUnformatted(i18n.Get("about.subtitle"));
        ImGui::PopStyleColor();

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        const int builtCount = CountBuiltModules(state.slots);
        const std::string builtStr = std::to_string(builtCount);
        const std::string totalStr = std::to_string(kModuleCount);

        ImGui::PushStyleColor(ImGuiCol_Text, p.fgHot);
        ImGui::TextUnformatted(i18n.Format("about.version", { state.productVersionUtf8 }).c_str());
        ImGui::TextUnformatted(i18n.Get("about.target"));
        ImGui::TextUnformatted(i18n.Format("about.modules", { builtStr, totalStr }).c_str());
        ImGui::PopStyleColor();

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        ImGui::PushStyleColor(ImGuiCol_Text, p.fgMid);
        ImGui::TextWrapped("%s", i18n.Format("about.credit_ui", { ImGui::GetVersion() }).c_str());
        ImGui::TextWrapped("%s", i18n.Get("about.credit_fonts"));
        ImGui::TextWrapped("%s", i18n.Get("about.credit_audio"));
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
        if (ImGui::Button(i18n.Label("about.close_btn", "AboutClose").c_str(), ImVec2(buttonW, 0.0f)) || ImGui::IsKeyPressed(ImGuiKey_Escape))
        {
            ImGui::CloseCurrentPopup();
            state.aboutOpen = false;
            state.RequestFrames();
        }
        ImGui::PopStyleColor(4);

        ImGui::EndPopup();
    }
}
