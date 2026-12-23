#include "pch.h"

#include "Views/Views.h"
#include "App.h"
#include "JsonDoc.h"
#include "ModuleCatalog.h"
#include "PanelLayout.h"
#include "Theme.h"
#include "Views/Widgets.h"

namespace SettingsGui::Views
{
    namespace
    {
        constexpr float kIconSize = 14.0f;

        // One heading or shortcut in the column layout.
        struct PanelItem
        {
            const ModuleSlotInfo* slot = nullptr;
            size_t slotIndex = 0;
            size_t rowIndex = 0;
            bool heading = false;
        };

        std::string ToLowerAscii(std::string_view input)
        {
            std::string out(input);
            for (char& ch : out)
            {
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            }
            return out;
        }

        // The words to search for. "ctrl+shift s" is three words.
        std::vector<std::string> SplitSearch(std::string_view text)
        {
            std::vector<std::string> words;
            std::string word;
            for (const char ch : ToLowerAscii(text) + " ")
            {
                if (ch != ' ' && ch != '+')
                {
                    word.push_back(ch);
                }
                else if (!word.empty())
                {
                    words.push_back(std::exchange(word, {}));
                }
            }
            return words;
        }

        bool HasConflict(const ShortcutRowState& row) noexcept
        {
            return !row.internalConflictRows.empty() || row.systemConflict;
        }

        bool RowMatches(const AppState& state, const ShortcutRowDescriptor& desc, const ShortcutRowState& row, std::string_view moduleName, const std::vector<std::string>& words)
        {
            // The same rows that the header counts.
            if (state.ledgerConflictsOnly && row.internalConflictRows.empty())
            {
                return false;
            }
            if (words.empty())
            {
                return true;
            }
            const std::string text = ToLowerAscii(
                std::string(moduleName) + " " + App::LocalizedShortcutLabel(state, desc) + " " + WideToUtf8(desc.actionLabel) + " " +
                (desc.kind != ShortcutRowKind::Chord ? "" : IsUnassigned(row.chord) ? state.Tr("ledger.unassigned") : row.displayChordUtf8.c_str()));
            return std::all_of(words.begin(), words.end(), [&text](const std::string& word) { return text.find(word) != std::string::npos; });
        }

        std::string ConflictText(const AppState& state, const ShortcutRowState& row)
        {
            const auto rows = GetShortcutRows();
            std::string text;
            if (!row.internalConflictRows.empty())
            {
                text = state.Tr("ledger.conflicts_with");
                for (const size_t other : row.internalConflictRows)
                {
                    if (other < rows.size())
                    {
                        text += std::string("\n") + App::LocalizedModuleName(state, rows[other].moduleKey) + ": " + App::LocalizedShortcutLabel(state, rows[other]);
                    }
                }
            }
            if (row.systemConflict)
            {
                text += std::string(text.empty() ? "" : "\n") + state.Tr("ledger.system_conflict");
            }
            return text;
        }

        // The width of what stands at the right of a row: icons, then keys, a list or a switch.
        float ValueWidth(const AppState& state, size_t rowIndex)
        {
            const float scale = state.GetDpiScale();
            const ShortcutRowDescriptor& desc = GetShortcutRows()[rowIndex];
            const ShortcutRowState& row = state.shortcutRowStates[rowIndex];
            float width = 0.0f;
            switch (desc.kind)
            {
            case ShortcutRowKind::Chord:
                width = row.chips.empty() ? ImGui::CalcTextSize(state.Tr("ledger.unassigned")).x : Widgets::KeycapsWidth(row.chips, scale);
                break;
            case ShortcutRowKind::Enum:
                width = ImGui::CalcTextSize(App::LocalizedEnumOption(state, desc, row.intValue)).x + 32.0f * scale;
                break;
            case ShortcutRowKind::Bool:
                width = Widgets::SwitchWidth(scale);
                break;
            }
            const float icon = (kIconSize + 7.0f) * scale;
            return width + (HasConflict(row) ? icon : 0.0f) + (App::IsRowAtDefault(state, rowIndex) ? 0.0f : icon);
        }

        float NameWidth(const AppState& state, size_t rowIndex, float width)
        {
            const float scale = state.GetDpiScale();
            const float nameWidth = width - ValueWidth(state, rowIndex) - 12.0f * scale;
            // Too narrow: the keys go on their own line under the name.
            return nameWidth < Panel::kMinNameWidth * scale ? width : nameWidth;
        }

        float RowHeight(const AppState& state, size_t rowIndex, float width)
        {
            const float scale = state.GetDpiScale();
            const float nameWidth = NameWidth(state, rowIndex, width);
            const float nameHeight = ImGui::CalcTextSize(App::LocalizedShortcutLabel(state, GetShortcutRows()[rowIndex]), nullptr, false, nameWidth).y;
            if (nameWidth == width)
            {
                return nameHeight + (Panel::kKeyHeight + 12.0f) * scale;
            }
            return std::max(Panel::kRowHeight * scale, nameHeight + 8.0f * scale);
        }

        void RenderCapture(const AppState& state, const char* name, const ImVec2& pos, const ImVec2& size)
        {
            const auto& p = Theme::GetOverseerPalette();
            const float scale = state.GetDpiScale();
            ImDrawList* dl = ImGui::GetWindowDrawList();

            const HotkeyChord held = state.hotkeyCapture.GetHeldModifiers();
            std::vector<std::string> keys;
            for (const auto& [down, key] : { std::pair{ held.win, "Win" }, std::pair{ held.ctrl, "Ctrl" }, std::pair{ held.alt, "Alt" }, std::pair{ held.shift, "Shift" } })
            {
                if (down)
                {
                    keys.emplace_back(key);
                }
            }

            const char* prompt = state.Tr("ledger.capture_prompt");
            const float textY = std::floor(pos.y + (size.y - ImGui::GetFontSize()) * 0.5f);
            float x = pos.x + size.x;
            if (keys.empty())
            {
                x -= ImGui::CalcTextSize(prompt).x;
                dl->AddText(ImVec2(x, textY), Theme::ToU32(p.fgPrimary), prompt);
            }
            else
            {
                x -= Widgets::KeycapsWidth(keys, scale) + ImGui::CalcTextSize(" + ...").x;
                Widgets::DrawKeycaps(dl, keys, ImVec2(x, std::floor(pos.y + (size.y - Panel::kKeyHeight * scale) * 0.5f)), scale, 1.0f, Theme::ToU32(p.fgPrimary));
                dl->AddText(ImVec2(x + Widgets::KeycapsWidth(keys, scale), textY), Theme::ToU32(p.fgPrimary), " + ...");
            }
            dl->AddText(ImVec2(pos.x, textY), Theme::ToU32(p.fgHot), Widgets::Ellipsize(name, x - pos.x - 12.0f * scale).c_str());
        }

        void RenderRow(AppState& state, const PanelItem& item, const ImVec2& pos, const ImVec2& size)
        {
            const auto& p = Theme::GetOverseerPalette();
            const float scale = state.GetDpiScale();
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const size_t rowIndex = item.rowIndex;
            const ShortcutRowDescriptor& desc = GetShortcutRows()[rowIndex];
            const ShortcutRowState& row = state.shortcutRowStates[rowIndex];
            const std::string name = App::LocalizedShortcutLabel(state, desc);
            const bool capturing = state.hotkeyCapture.IsCapturingRow(rowIndex);
            const bool conflict = HasConflict(row);
            // Shortcuts of a module that is off do nothing, so they step back. They can still be changed.
            const float alpha = !item.slot->built ? Panel::kUnavailableAlpha : item.slot->enabled ? 1.0f : p.offAlpha;

            ImGui::PushID(static_cast<int>(rowIndex));
            ImGui::BeginDisabled(!item.slot->built);

            const float nameWidth = NameWidth(state, rowIndex, size.x);
            const bool stacked = nameWidth == size.x;
            const float nameHeight = ImGui::CalcTextSize(name.c_str(), nullptr, false, nameWidth).y;
            const float nameY = std::floor(stacked ? pos.y + 4.0f * scale : pos.y + (size.y - nameHeight) * 0.5f);
            const float keyHeight = std::floor(Panel::kKeyHeight * scale);
            const float valueY = std::floor(stacked ? nameY + nameHeight + 4.0f * scale : pos.y + (size.y - keyHeight) * 0.5f);
            const float icon = std::floor(kIconSize * scale);
            float x = std::floor(pos.x + size.x - ValueWidth(state, rowIndex));

            // The reset icon lies on top of the row button, so it comes first and takes the mouse.
            const bool changed = !capturing && !App::IsRowAtDefault(state, rowIndex);
            bool reset = false;
            bool resetLit = false;
            if (changed)
            {
                const float pad = std::floor(4.0f * scale);
                ImGui::SetCursorScreenPos(ImVec2(x - pad, valueY));
                reset = ImGui::InvisibleButton("##reset", ImVec2(icon + pad * 2.0f, keyHeight), ImGuiButtonFlags_EnableNav);
                resetLit = ImGui::IsItemHovered() || (ImGui::IsItemFocused() && ImGui::GetIO().NavVisible);
                if (resetLit)
                {
                    ImGui::SetTooltip("%s", state.Tr("ledger.reset_default"));
                }
            }

            // The rest of the row is one button.
            const float bleed = std::floor(6.0f * scale);
            const ImVec2 boxMin(pos.x - bleed, pos.y);
            const ImVec2 boxMax(pos.x + size.x + bleed, pos.y + size.y);
            ImGui::SetCursorScreenPos(boxMin);
            const bool clicked = ImGui::InvisibleButton("##row", ImVec2(boxMax.x - boxMin.x, size.y), ImGuiButtonFlags_EnableNav);
            const bool hovered = ImGui::IsItemHovered();
            const bool focused = ImGui::IsItemFocused() && ImGui::GetIO().NavVisible;
            if (hovered && conflict && !capturing)
            {
                ImGui::SetTooltip("%s", ConflictText(state, row).c_str());
            }

            if (capturing)
            {
                dl->AddRectFilled(boxMin, boxMax, Theme::ToU32(p.fgPrimary, 0.12f), 2.0f * scale);
                dl->AddRect(boxMin, boxMax, Theme::ToU32(p.fgPrimary), 2.0f * scale, 0, 1.0f * scale);
                RenderCapture(state, name.c_str(), pos, size);
            }
            else
            {
                if (hovered || focused || ImGui::IsPopupOpen("##options"))
                {
                    dl->AddRectFilled(boxMin, boxMax, Theme::ToU32(p.bgPanel), 2.0f * scale);
                    dl->AddRect(boxMin, boxMax, Theme::ToU32(p.lineDim), 2.0f * scale, 0, 1.0f * scale);
                }

                dl->AddText(
                    ImGui::GetFont(),
                    ImGui::GetFontSize(),
                    ImVec2(pos.x, nameY),
                    Theme::ToU32(row.writeError ? p.stateError : p.fgHot, alpha),
                    name.c_str(),
                    nullptr,
                    nameWidth);

                const float textY = std::floor(valueY + (keyHeight - ImGui::GetFontSize()) * 0.5f);
                const float iconY = std::floor(valueY + (keyHeight - icon) * 0.5f);
                const ImVec4& conflictColor = row.internalConflictRows.empty() ? p.stateWarn : p.stateError;
                if (changed)
                {
                    state.iconAtlas.DrawIcon(dl, UiIcon::Reset, ImVec2(x, iconY), ImVec2(x + icon, iconY + icon), Theme::ToU32(resetLit ? p.fgPrimary : p.fgMid, alpha));
                    x += icon + std::floor(7.0f * scale);
                }
                if (conflict)
                {
                    state.iconAtlas.DrawIcon(dl, UiIcon::Warning, ImVec2(x, iconY), ImVec2(x + icon, iconY + icon), Theme::ToU32(conflictColor, alpha));
                    x += icon + std::floor(7.0f * scale);
                }

                switch (desc.kind)
                {
                case ShortcutRowKind::Chord:
                    if (row.chips.empty())
                    {
                        dl->AddText(ImVec2(x, textY), Theme::ToU32(p.fgMid, alpha), state.Tr("ledger.unassigned"));
                    }
                    else
                    {
                        Widgets::DrawKeycaps(dl, row.chips, ImVec2(x, valueY), scale, alpha, conflict ? Theme::ToU32(conflictColor, alpha) : 0);
                    }
                    break;
                case ShortcutRowKind::Enum:
                {
                    const ImVec2 end(pos.x + size.x, valueY + keyHeight);
                    dl->AddRectFilled(ImVec2(x, valueY), end, Theme::ToU32(p.bgRaised, alpha), 3.0f * scale);
                    dl->AddRect(ImVec2(x, valueY), end, Theme::ToU32(p.fgMid, alpha), 3.0f * scale);
                    dl->AddText(ImVec2(x + 8.0f * scale, textY), Theme::ToU32(p.fgHot, alpha), App::LocalizedEnumOption(state, desc, row.intValue));
                    const ImVec2 arrow(end.x - 11.0f * scale, valueY + keyHeight * 0.5f);
                    dl->AddTriangleFilled(
                        ImVec2(arrow.x - 4.0f * scale, arrow.y - 2.0f * scale),
                        ImVec2(arrow.x + 4.0f * scale, arrow.y - 2.0f * scale),
                        ImVec2(arrow.x, arrow.y + 3.0f * scale),
                        Theme::ToU32(p.fgMid, alpha));
                    break;
                }
                case ShortcutRowKind::Bool:
                    Widgets::DrawSwitch(dl, ImVec2(x, std::floor(valueY + (keyHeight - Widgets::SwitchHeight(scale)) * 0.5f)), scale, row.boolValue, alpha);
                    break;
                }
            }

            if (reset)
            {
                state.hotkeyCapture.Cancel();
                App::ResetRowToDefault(state, rowIndex);
            }
            else if (clicked)
            {
                switch (desc.kind)
                {
                case ShortcutRowKind::Chord:
                    if (capturing)
                    {
                        state.hotkeyCapture.Cancel();
                        App::PlayUiSound(state, PowerToys::Sound::SoundId::UiCancel);
                    }
                    else
                    {
                        App::StartHotkeyCapture(state, rowIndex);
                    }
                    break;
                case ShortcutRowKind::Enum:
                    ImGui::OpenPopup("##options");
                    break;
                case ShortcutRowKind::Bool:
                    App::CommitBoolEdit(state, rowIndex, !row.boolValue);
                    break;
                }
                state.RequestFrames();
            }

            if (desc.kind == ShortcutRowKind::Enum)
            {
                ImGui::SetNextWindowPos(ImVec2(boxMax.x, boxMax.y), ImGuiCond_Appearing, ImVec2(1.0f, 0.0f));
                if (ImGui::BeginPopup("##options"))
                {
                    for (const EnumOption& option : desc.enumOptions)
                    {
                        const bool selected = option.value == row.intValue;
                        if (ImGui::MenuItem(App::LocalizedEnumOption(state, desc, option.value), nullptr, selected) && !selected)
                        {
                            App::CommitEnumEdit(state, rowIndex, option.value);
                        }
                    }
                    ImGui::EndPopup();
                }
            }

            ImGui::EndDisabled();
            ImGui::PopID();
        }

        void RenderHeading(const AppState& state, const PanelItem& item, const ImVec2& pos, float width)
        {
            const auto& p = Theme::GetOverseerPalette();
            const float scale = state.GetDpiScale();
            const bool on = item.slot->built && item.slot->enabled;
            ImDrawList* dl = ImGui::GetWindowDrawList();
            ImGui::PushFont(state.fonts.Display(), Panel::kHeadingSize);
            dl->AddText(pos, Theme::ToU32(on ? p.fgPrimary : p.fgMid), Widgets::Ellipsize(state.displayNamesUtf8[item.slotIndex], width).c_str());
            ImGui::PopFont();
            const float lineY = std::floor(pos.y + (Panel::kHeadingSize + 5.0f) * scale);
            dl->AddLine(ImVec2(pos.x, lineY), ImVec2(pos.x + width, lineY), Theme::ToU32(p.lineDim), 1.0f * scale);
        }

        void RenderColumns(AppState& state, const std::vector<PanelItem>& items)
        {
            const float scale = state.GetDpiScale();
            const float available = ImGui::GetContentRegionAvail().x;
            const float gap = Panel::kColumnGap * scale;
            const int columns = Panel::CountColumns(available, Panel::kMinColumnWidth * scale, gap);
            const float width = std::floor((available - gap * static_cast<float>(columns - 1)) / static_cast<float>(columns));

            std::vector<Panel::FlowItem> flowItems;
            flowItems.reserve(items.size());
            for (const PanelItem& item : items)
            {
                flowItems.push_back({ .height = item.heading ? Panel::kHeadingHeight * scale : RowHeight(state, item.rowIndex, width),
                                      .gapBefore = item.heading ? Panel::kHeadingGap * scale : 0.0f,
                                      .heading = item.heading });
            }

            const Panel::Flow flow = Panel::FlowColumns(flowItems, columns);
            const ImVec2 origin = ImGui::GetCursorScreenPos();
            for (const Panel::FlowPlacement& placement : flow.placements)
            {
                const PanelItem& item = items[placement.item];
                const ImVec2 pos(origin.x + static_cast<float>(placement.column) * (width + gap), std::floor(origin.y + placement.y));
                if (item.heading)
                {
                    RenderHeading(state, item, pos, width);
                }
                else
                {
                    RenderRow(state, item, pos, ImVec2(width, flowItems[placement.item].height));
                }
            }
            ImGui::SetCursorScreenPos(origin);
            ImGui::Dummy(ImVec2(available, flow.height + 12.0f * scale));
        }
    }

    void RenderShortcutPanel(AppState& state, const ImVec2& pos, const ImVec2& size)
    {
        const auto& p = Theme::GetOverseerPalette();
        const float scale = state.GetDpiScale();

        // Always reserve room for the scroll bar, so text does not reflow. Hide the bar when everything fits.
        ImGui::SetCursorPos(pos);
        ImGui::PushStyleColor(ImGuiCol_ChildBg, p.bgVoid);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Panel::kBodyPaddingX * scale, Panel::kBodyPaddingY * scale));
        for (const ImGuiCol color : { ImGuiCol_ScrollbarGrab, ImGuiCol_ScrollbarGrabHovered, ImGuiCol_ScrollbarGrabActive })
        {
            ImGui::PushStyleColor(color, state.ledgerScrolls ? ImGui::GetStyleColorVec4(color) : ImVec4());
        }
        ImGui::BeginChild("##shortcuts", size, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_AlwaysVerticalScrollbar);
        ImGui::PopStyleColor(4);
        ImGui::PopStyleVar(2);
        state.ledgerScrolls = ImGui::GetScrollMaxY() > 0.0f;

        const std::vector<std::string> words = SplitSearch(state.ledgerFilterBuf.data());
        std::vector<PanelItem> items;
        for (size_t slotIndex = 0; slotIndex < state.slots.size(); ++slotIndex)
        {
            const ModuleSlotInfo& slot = state.slots[slotIndex];
            if (!slot.occupied)
            {
                continue;
            }
            bool headingAdded = false;
            for (const size_t rowIndex : GetShortcutRowIndicesForModule(slot.settingsKey))
            {
                if (rowIndex >= state.shortcutRowStates.size() ||
                    !RowMatches(state, GetShortcutRows()[rowIndex], state.shortcutRowStates[rowIndex], state.displayNamesUtf8[slotIndex], words))
                {
                    continue;
                }
                if (!std::exchange(headingAdded, true))
                {
                    items.push_back({ .slot = &slot, .slotIndex = slotIndex, .heading = true });
                }
                items.push_back({ .slot = &slot, .slotIndex = slotIndex, .rowIndex = rowIndex });
            }
        }

        if (items.empty())
        {
            ImGui::PushStyleColor(ImGuiCol_Text, p.fgMid);
            ImGui::TextWrapped("%s", state.Tr("ledger.no_matches"));
            ImGui::PopStyleColor();
        }
        else
        {
            RenderColumns(state, items);
        }
        ImGui::EndChild();
    }
}
