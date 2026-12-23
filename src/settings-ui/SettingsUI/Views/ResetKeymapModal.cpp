#include "pch.h"

#include "Views/Views.h"
#include "App.h"
#include "ModuleCatalog.h"
#include "Theme.h"
#include "Views/Widgets.h"

namespace SettingsGui::Views
{
    namespace
    {
        std::string ValueText(const AppState& state, const ShortcutRowDescriptor& desc, const HotkeyChord& chord, int intValue, bool boolValue)
        {
            switch (desc.kind)
            {
            case ShortcutRowKind::Chord:
                return IsUnassigned(chord) ? state.Tr("ledger.unassigned") : ToDisplayString(chord);
            case ShortcutRowKind::Enum:
                return App::LocalizedEnumOption(state, desc, intValue);
            case ShortcutRowKind::Bool:
                return state.Tr(boolValue ? "value.on" : "value.off");
            }
            return {};
        }

        void RenderChanges(const AppState& state, const std::vector<size_t>& changed)
        {
            const auto& p = Theme::GetOverseerPalette();
            const float scale = state.GetDpiScale();
            const auto rows = GetShortcutRows();
            const float rowHeight = ImGui::GetTextLineHeight() + 10.0f * scale;
            const float height = rowHeight * static_cast<float>(std::min<size_t>(changed.size(), 10) + 1) + 2.0f * scale;

            ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(6.0f * scale, 5.0f * scale));
            constexpr ImGuiTableFlags kFlags = ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
            if (ImGui::BeginTable("##changes", 3, kFlags, ImVec2(0.0f, height)))
            {
                ImGui::TableSetupScrollFreeze(0, 1);
                ImGui::TableSetupColumn(state.Tr("reset.column_shortcut"), ImGuiTableColumnFlags_None, 1.7f);
                ImGui::TableSetupColumn(state.Tr("reset.column_now"), ImGuiTableColumnFlags_None, 1.0f);
                ImGui::TableSetupColumn(state.Tr("reset.column_default"), ImGuiTableColumnFlags_None, 1.0f);
                ImGui::PushStyleColor(ImGuiCol_Text, p.fgMid);
                ImGui::TableHeadersRow();
                ImGui::PopStyleColor();
                for (const size_t index : changed)
                {
                    const ShortcutRowDescriptor& desc = rows[index];
                    const ShortcutRowState& row = state.shortcutRowStates[index];
                    const std::string name = std::string(App::LocalizedModuleName(state, desc.moduleKey)) + ": " + App::LocalizedShortcutLabel(state, desc);
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextWrapped("%s", name.c_str());
                    ImGui::TableNextColumn();
                    ImGui::PushStyleColor(ImGuiCol_Text, p.fgMid);
                    ImGui::TextWrapped("%s", ValueText(state, desc, row.chord, row.intValue, row.boolValue).c_str());
                    ImGui::PopStyleColor();
                    ImGui::TableNextColumn();
                    ImGui::TextWrapped("%s", ValueText(state, desc, desc.defaultChord, desc.defaultIntValue, desc.defaultBoolValue).c_str());
                }
                ImGui::EndTable();
            }
            ImGui::PopStyleVar();
        }
    }

    void RenderResetKeymapModal(AppState& state)
    {
        const float scale = state.GetDpiScale();
        const std::string modalId = state.i18n.Label("reset.title", "ResetKeymapModal");

        if (std::exchange(state.requestOpenResetKeymap, false))
        {
            // Another program may have changed the module files, so show what is really there.
            App::ReloadAllFromDisk(state);
            ImGui::OpenPopup(modalId.c_str());
            state.RequestFrames();
        }

        if (!Widgets::BeginDialog(modalId.c_str(), scale))
        {
            return;
        }

        std::vector<size_t> changed;
        for (size_t i = 0; i < state.shortcutRowStates.size(); ++i)
        {
            if (!App::IsRowAtDefault(state, i))
            {
                changed.push_back(i);
            }
        }

        if (changed.empty())
        {
            ImGui::TextWrapped("%s", state.Tr("reset.nothing"));
        }
        else
        {
            const std::string count = std::to_string(changed.size());
            ImGui::TextWrapped("%s", state.i18n.Format("reset.message", { count }).c_str());
            RenderChanges(state, changed);
        }
        ImGui::Spacing();

        const std::string cancel = state.i18n.Label(changed.empty() ? "reset.close" : "reset.cancel", "Cancel");
        const std::string confirm = state.i18n.Label("reset.confirm", "Confirm");
        const float cancelWidth = Widgets::DialogButtonWidth(cancel.c_str(), scale);
        const float confirmWidth = Widgets::DialogButtonWidth(confirm.c_str(), scale);
        Widgets::AlignRight(cancelWidth + (changed.empty() ? 0.0f : confirmWidth + ImGui::GetStyle().ItemSpacing.x));
        bool close = ImGui::Button(cancel.c_str(), ImVec2(cancelWidth, 0.0f));
        ImGui::SetItemDefaultFocus();
        close = close || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
        if (!changed.empty())
        {
            ImGui::SameLine();
            if (Widgets::PrimaryButton(confirm.c_str(), ImVec2(confirmWidth, 0.0f)))
            {
                App::ResetKeymapToDefault(state);
                close = true;
            }
        }
        if (close)
        {
            ImGui::CloseCurrentPopup();
            state.RequestFrames();
        }
        ImGui::EndPopup();
    }
}
