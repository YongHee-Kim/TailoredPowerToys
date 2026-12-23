#include "pch.h"

#include "Views/Views.h"
#include "App.h"
#include "Theme.h"
#include "Views/Widgets.h"

namespace SettingsGui::Views
{
    void RenderAboutModal(AppState& state)
    {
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

        state.aboutOpen = Widgets::BeginDialog(modalId.c_str(), scale);
        if (!state.aboutOpen)
        {
            return;
        }

        ImGui::PushFont(state.fonts.Display());
        ImGui::PushStyleColor(ImGuiCol_Text, p.fgPrimary);
        ImGui::TextUnformatted(i18n.Get("about.brand"));
        ImGui::PopStyleColor();
        ImGui::PopFont();

        ImGui::PushStyleColor(ImGuiCol_Text, p.fgMid);
        ImGui::TextUnformatted(i18n.Get("about.subtitle"));
        ImGui::PopStyleColor();
        ImGui::Separator();

        const std::string built = std::to_string(CountBuiltModules(state.slots));
        const std::string total = std::to_string(kModuleCount);
        const float labelWidth = 120.0f * scale;
        Widgets::DetailRow(i18n.Get("about.version"), state.productVersionUtf8, labelWidth);
        Widgets::DetailRow(i18n.Get("about.target"), i18n.Get("about.target_value"), labelWidth);
        Widgets::DetailRow(i18n.Get("about.modules"), i18n.Format("about.modules_value", { built, total }), labelWidth);
        ImGui::Separator();

        ImGui::PushStyleColor(ImGuiCol_Text, p.fgMid);
        ImGui::TextWrapped("%s", i18n.Format("about.credit_ui", { ImGui::GetVersion() }).c_str());
        ImGui::TextWrapped("%s", i18n.Get("about.credit_fonts"));
        ImGui::TextWrapped("%s", i18n.Get("about.credit_audio"));
        ImGui::PopStyleColor();
        ImGui::Spacing();

        const std::string close = i18n.Label("about.close_btn", "AboutClose");
        const float width = Widgets::DialogButtonWidth(close.c_str(), scale);
        Widgets::AlignRight(width);
        const bool clicked = ImGui::Button(close.c_str(), ImVec2(width, 0.0f));
        ImGui::SetItemDefaultFocus();
        if (clicked || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        {
            ImGui::CloseCurrentPopup();
            state.aboutOpen = false;
            state.RequestFrames();
        }
        ImGui::EndPopup();
    }
}
