#include "pch.h"

#include "Views/Views.h"
#include "App.h"
#include "PanelLayout.h"
#include "Theme.h"
#include "Views/Widgets.h"

namespace SettingsGui::Views
{
    namespace
    {
        constexpr char kDragPayloadType[] = "TPT_MODULE";

        void RenderModuleTooltip(const AppState& state, size_t slotIndex)
        {
            const auto& p = Theme::GetOverseerPalette();
            const ModuleSlotInfo& slot = state.slots[slotIndex];
            ImGui::BeginTooltip();
            ImGui::PushTextWrapPos(320.0f * state.GetDpiScale());
            ImGui::TextUnformatted(state.descriptionsUtf8[slotIndex].c_str());
            if (!slot.built)
            {
                ImGui::PushStyleColor(ImGuiCol_Text, p.stateWarn);
                ImGui::TextUnformatted(state.Tr("modules.not_installed"));
                ImGui::PopStyleColor();
            }
            if (state.slotWriteError[slotIndex])
            {
                ImGui::PushStyleColor(ImGuiCol_Text, p.stateError);
                ImGui::TextUnformatted(state.slotWriteErrorMsg[slotIndex].c_str());
                ImGui::PopStyleColor();
            }
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
    }

    void RenderModuleList(AppState& state, const ImVec2& pos, const ImVec2& size)
    {
        const auto& p = Theme::GetOverseerPalette();
        const float scale = state.GetDpiScale();
        ImGui::GetWindowDrawList()->AddLine(
            ImVec2(pos.x + size.x, pos.y),
            ImVec2(pos.x + size.x, pos.y + size.y),
            Theme::ToU32(p.lineDim),
            std::max(1.0f, std::floor(scale)));

        ImGui::SetCursorPos(pos);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f * scale, 8.0f * scale));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
        ImGui::BeginChild("##modules", size, ImGuiChildFlags_AlwaysUseWindowPadding);
        ImGui::PopStyleVar(3);
        ImDrawList* dl = ImGui::GetWindowDrawList();

        int hoveredSlot = -1;
        int moveFrom = -1;
        int moveTo = -1;
        for (int i = 0; i < kGridSlotCount; ++i)
        {
            const auto index = static_cast<size_t>(i);
            const ModuleSlotInfo& slot = state.slots[index];
            if (!slot.occupied)
            {
                continue;
            }

            ImGui::PushID(i);
            const ImVec2 start = ImGui::GetCursorScreenPos();
            const ImVec2 itemSize(ImGui::GetContentRegionAvail().x, std::floor(Panel::kRailItemHeight * scale));
            const ImVec2 end(start.x + itemSize.x, start.y + itemSize.y);
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
            const bool clicked = ImGui::InvisibleButton("##module", itemSize, ImGuiButtonFlags_EnableNav);
            ImGui::PopStyleVar();
            const bool hovered = ImGui::IsItemHovered();
            const bool showTooltip = ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip);
            const bool focused = ImGui::IsItemFocused() && ImGui::GetIO().NavVisible;

            // Drag to change the order.
            if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip))
            {
                if (!std::exchange(state.moduleDragged, true))
                {
                    App::PlayUiSound(state, PowerToys::Sound::SoundId::UiDragPickup);
                }
                ImGui::SetDragDropPayload(kDragPayloadType, &i, sizeof(i));
                ImGui::EndDragDropSource();
            }
            int dropFrom = -1;
            if (ImGui::BeginDragDropTarget())
            {
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(
                        kDragPayloadType,
                        ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect);
                    payload != nullptr && payload->DataSize == sizeof(int))
                {
                    dropFrom = *static_cast<const int*>(payload->Data);
                    if (payload->IsDelivery())
                    {
                        moveFrom = dropFrom;
                        moveTo = i;
                    }
                }
                ImGui::EndDragDropTarget();
            }

            if (ImGui::BeginPopupContextItem("##context"))
            {
                // No module has a settings page yet. When one does, enable this and open the page.
                ImGui::MenuItem(state.i18n.Label("modules.ctx_go_to_settings", "GoToSettings").c_str(), nullptr, false, false);
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                {
                    ImGui::SetTooltip("%s", state.Tr("modules.no_settings_page"));
                }
                ImGui::EndPopup();
            }

            if (hovered || focused || ImGui::IsPopupOpen("##context"))
            {
                dl->AddRectFilled(start, end, Theme::ToU32(p.bgRaised), 2.0f * scale);
            }

            const bool dragging = state.moduleDragged && ImGui::IsItemActive();
            const bool on = slot.built && slot.enabled;
            const float alpha = !slot.built ? Panel::kUnavailableAlpha : dragging ? 0.5f : 1.0f;
            const ImVec4& color = state.slotWriteError[index] ? p.stateError : on ? p.fgHot : p.fgMid;

            const float iconSize = std::floor(18.0f * scale);
            const ImVec2 iconMin(start.x + std::floor(5.0f * scale), start.y + std::floor((itemSize.y - iconSize) * 0.5f));
            state.iconAtlas.DrawModuleIcon(dl, slot.atlasIndex, slot.accent, iconMin, ImVec2(iconMin.x + iconSize, iconMin.y + iconSize), color, alpha);

            const float switchX = end.x - Widgets::SwitchWidth(scale) - std::floor(5.0f * scale);
            const float textX = iconMin.x + iconSize + std::floor(6.0f * scale);
            const float textWidth = (slot.built ? switchX : end.x) - textX - std::floor(4.0f * scale);
            dl->AddText(
                ImVec2(textX, start.y + std::floor((itemSize.y - ImGui::GetFontSize()) * 0.5f)),
                Theme::ToU32(color, alpha),
                Widgets::Ellipsize(state.displayNamesUtf8[index], textWidth).c_str());
            if (slot.built)
            {
                Widgets::DrawSwitch(dl, ImVec2(switchX, start.y + std::floor((itemSize.y - Widgets::SwitchHeight(scale)) * 0.5f)), scale, on, alpha);
            }

            if (dropFrom >= 0 && dropFrom != i)
            {
                const float y = dropFrom < i ? end.y : start.y;
                dl->AddLine(ImVec2(start.x, y), ImVec2(end.x, y), Theme::ToU32(p.fgPrimary), 2.0f * scale);
            }

            if (clicked && !state.moduleDragged)
            {
                App::ToggleModuleSlot(state, i);
            }
            if (hovered)
            {
                hoveredSlot = i;
                if (showTooltip && !state.moduleDragged)
                {
                    RenderModuleTooltip(state, index);
                }
                else
                {
                    state.RequestFrames(2); // Until the tooltip delay is over.
                }
            }
            ImGui::PopID();
        }
        ImGui::EndChild();

        if (moveFrom >= 0)
        {
            App::MoveModule(state, moveFrom, moveTo);
        }
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            state.moduleDragged = false;
        }
        if (std::exchange(state.lastHoveredSlot, hoveredSlot) != hoveredSlot && hoveredSlot >= 0 && !state.moduleDragged)
        {
            App::PlayHoverTick(state);
        }
    }
}
