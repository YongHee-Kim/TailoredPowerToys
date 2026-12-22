#include "pch.h"

#include "Views/Views.h"
#include "App.h"
#include "IconAtlas.h"
#include "JsonDoc.h"
#include "ModuleCatalog.h"
#include "Theme.h"

namespace SettingsGui::Views
{
    namespace
    {
        std::string ToLowerAscii(std::string_view input)
        {
            std::string out;
            out.reserve(input.size());
            for (const unsigned char ch : input)
            {
                out.push_back(static_cast<char>(std::tolower(ch)));
            }
            return out;
        }

        bool ContainsCaseInsensitive(std::string_view haystack, std::string_view needleLower)
        {
            if (needleLower.empty())
            {
                return true;
            }
            const std::string hayLower = ToLowerAscii(haystack);
            return hayLower.find(needleLower) != std::string::npos;
        }

        bool RowMatchesFilter(
            const AppState& state,
            const ShortcutRowDescriptor& desc,
            const ShortcutRowState& rowState,
            std::string_view moduleDisplayUtf8,
            std::string_view needleLower,
            bool conflictsOnly)
        {
            if (conflictsOnly)
            {
                const bool hasConflict = !rowState.internalConflictRows.empty() || rowState.systemConflict;
                if (!hasConflict)
                {
                    return false;
                }
            }

            if (needleLower.empty())
            {
                return true;
            }

            const std::string actionUtf8 = App::LocalizedShortcutLabel(state, desc);
            const std::string rawActionUtf8 = WideToUtf8(desc.actionLabel);
            if (ContainsCaseInsensitive(moduleDisplayUtf8, needleLower) ||
                ContainsCaseInsensitive(actionUtf8, needleLower) ||
                ContainsCaseInsensitive(rawActionUtf8, needleLower))
            {
                return true;
            }

            if (desc.kind == ShortcutRowKind::Chord &&
                ContainsCaseInsensitive(rowState.displayChordUtf8, needleLower))
            {
                return true;
            }

            return false;
        }

        std::string FormatConflictTooltip(
            const AppState& state,
            const ShortcutRowState& rowState,
            std::span<const ShortcutRowDescriptor> allRows)
        {
            std::string text;
            if (!rowState.internalConflictRows.empty())
            {
                text += state.Tr("ledger.conflicts_with");
                for (const size_t otherIdx : rowState.internalConflictRows)
                {
                    if (otherIdx >= allRows.size())
                    {
                        continue;
                    }
                    const auto& other = allRows[otherIdx];
                    const std::string modName = App::LocalizedModuleName(state, other.moduleKey);
                    const std::string actName = App::LocalizedShortcutLabel(state, other);
                    text += "  - " + modName + " — " + actName + "\n";
                }
            }
            if (rowState.systemConflict)
            {
                if (!text.empty())
                {
                    text += "\n";
                }
                text += state.Tr("ledger.system_conflict");
            }
            return text;
        }

        void DrawKeycapChipRow(
            ImDrawList* dl,
            const AppState& state,
            const std::vector<std::string>& chips,
            const ImVec2& boxMin,
            const ImVec2& boxMax,
            bool isCapturing,
            bool isHovered,
            bool isFocused,
            bool hasInternalConflict,
            bool hasSystemConflict,
            bool isInstalled)
        {
            const auto& p = Theme::GetOverseerPalette();
            const float scale = state.GetDpiScale();
            const float rounding = 2.0f * scale;

            ImVec4 bgCol = isHovered ? p.lineDim : p.bgRaised;
            ImVec4 borderCol = p.lineDim;
            if (isCapturing)
            {
                bgCol = Theme::WithAlpha(p.fgPrimary, 0.14f);
                borderCol = p.fgPrimary;
            }
            else if (hasInternalConflict)
            {
                borderCol = p.stateError;
            }
            else if (hasSystemConflict)
            {
                borderCol = p.stateWarn;
            }
            else if (isHovered && isInstalled)
            {
                borderCol = p.fgPrimary;
            }

            dl->AddRectFilled(boxMin, boxMax, Theme::ToU32(bgCol), rounding);
            dl->AddRect(boxMin, boxMax, Theme::ToU32(borderCol), rounding, 0, (isCapturing ? 1.5f : 1.0f) * scale);

            if (isFocused)
            {
                dl->AddRect(
                    ImVec2(boxMin.x - 1.5f * scale, boxMin.y - 1.5f * scale),
                    ImVec2(boxMax.x + 1.5f * scale, boxMax.y + 1.5f * scale),
                    Theme::ToU32(p.fgHot),
                    rounding,
                    0,
                    1.5f * scale);
            }

            ImFont* font = state.fonts.Body();
            const float fontSize = ImGui::GetFontSize();
            const float padX = 7.0f * scale;
            const float centerY = (boxMin.y + boxMax.y) * 0.5f;

            if (isCapturing)
            {
                const int64_t nowMs = App::SteadyNowMs();
                const bool blinkOn = (nowMs >= state.captureCursorBlinkStopMs) || ((nowMs / 450) % 2 == 0);
                const HotkeyChord held = state.hotkeyCapture.GetHeldModifiers();
                std::string prompt = state.Tr("ledger.capture_prompt");
                if (HasAnyModifier(held))
                {
                    prompt = "> ";
                    if (held.win)
                    {
                        prompt += "[WIN] ";
                    }
                    if (held.ctrl)
                    {
                        prompt += "[CTRL] ";
                    }
                    if (held.alt)
                    {
                        prompt += "[ALT] ";
                    }
                    if (held.shift)
                    {
                        prompt += "[SHIFT] ";
                    }
                }
                if (blinkOn)
                {
                    prompt.push_back('_');
                }
                const ImVec2 ts = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, prompt.c_str());
                dl->AddText(
                    font,
                    fontSize,
                    ImVec2(std::floor(boxMin.x + padX), std::floor(centerY - ts.y * 0.5f)),
                    Theme::ToU32(p.fgPrimary),
                    prompt.c_str());
                return;
            }

            if (chips.empty())
            {
                const char* unassigned = state.Tr("ledger.unassigned");
                const ImVec2 ts = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, unassigned);
                dl->AddText(
                    font,
                    fontSize,
                    ImVec2(std::floor(boxMin.x + padX), std::floor(centerY - ts.y * 0.5f)),
                    Theme::ToU32(p.fgMid, 0.65f),
                    unassigned);
                return;
            }

            float cursorX = boxMin.x + padX;
            const float chipFontSize = std::max(10.0f, fontSize * 0.88f);
            const float chipPadX = 6.0f * scale;
            const float chipPadY = 2.0f * scale;
            const float chipGap = 4.0f * scale;
            const float chipMaxX = boxMax.x - padX;

            dl->PushClipRect(boxMin, boxMax, true);
            for (const std::string& chip : chips)
            {
                const ImVec2 ts = font->CalcTextSizeA(chipFontSize, FLT_MAX, 0.0f, chip.c_str());
                const float chipW = ts.x + chipPadX * 2.0f;
                const float chipH = ts.y + chipPadY * 2.0f;
                if (cursorX + chipW > chipMaxX && cursorX > boxMin.x + padX)
                {
                    break;
                }
                const ImVec2 cMin(std::floor(cursorX), std::floor(centerY - chipH * 0.5f));
                const ImVec2 cMax(cMin.x + chipW, cMin.y + chipH);
                dl->AddRectFilled(cMin, cMax, Theme::ToU32(p.bgPanel), rounding);
                dl->AddRect(cMin, cMax, Theme::ToU32(p.lineDim), rounding, 0, 1.0f * scale);
                dl->AddText(
                    font,
                    chipFontSize,
                    ImVec2(std::floor(cMin.x + chipPadX), std::floor(cMin.y + chipPadY)),
                    Theme::ToU32(isInstalled ? p.fgHot : p.fgMid),
                    chip.c_str());
                cursorX += chipW + chipGap;
            }
            dl->PopClipRect();
        }
    }

    void RenderShortcutLedger(AppState& state, float panelWidth)
    {
        const auto& p = Theme::GetOverseerPalette();
        const float scale = state.GetDpiScale();
        const auto catalog = GetModuleCatalog();
        const auto allRows = GetShortcutRows();

        ImGui::BeginChild("ShortcutLedgerPanel", ImVec2(panelWidth, 0.0f), ImGuiChildFlags_Borders);

        // Ctrl+F focuses the filter box when not capturing a hotkey or inside About modal.
        if (!state.hotkeyCapture.IsActive() &&
            !state.aboutOpen &&
            ImGui::GetIO().KeyCtrl &&
            ImGui::IsKeyPressed(ImGuiKey_F, false))
        {
            state.requestFocusFilter = true;
            state.RequestFrames();
        }

        // Panel header with ui_keycap icon and VT323 display font.
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 headerPos = ImGui::GetCursorScreenPos();
        const float headerIconSize = 20.0f * scale;
        state.iconAtlas.DrawIcon(
            dl,
            UiIcon::Keycap,
            ImVec2(headerPos.x, headerPos.y + 3.0f * scale),
            ImVec2(headerPos.x + headerIconSize, headerPos.y + 3.0f * scale + headerIconSize),
            Theme::ToU32(p.fgPrimary));

        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + headerIconSize + 8.0f * scale);
        ImGui::PushFont(state.fonts.Display());
        ImGui::PushStyleColor(ImGuiCol_Text, p.fgPrimary);
        ImGui::TextUnformatted(state.Tr("ledger.header"));
        ImGui::PopStyleColor();
        ImGui::PopFont();

        ImGui::Separator();

        // Filter input (Ctrl+F).
        if (state.requestFocusFilter)
        {
            ImGui::SetKeyboardFocusHere();
            state.requestFocusFilter = false;
        }
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::InputTextWithHint("##LedgerFilter", state.Tr("ledger.filter_hint"), state.ledgerFilterBuf.data(), state.ledgerFilterBuf.size()))
        {
            state.RequestFrames();
        }

        // Conflict toggle pill & active module filter chip.
        const bool showConflictPill = state.internalConflictCount > 0 || state.ledgerConflictsOnly;
        const bool showModuleChip = !state.ledgerModuleFilter.empty();
        if (showConflictPill || showModuleChip)
        {
            if (showConflictPill)
            {
                const std::string countStr = std::to_string(state.internalConflictCount);
                const std::string pillLabel = state.i18n.Format("ledger.conflicts_pill", { countStr }) + "###ConflictToggle";

                const ImVec4 pillBg = state.ledgerConflictsOnly ? p.stateError : Theme::WithAlpha(p.stateError, 0.20f);
                const ImVec4 pillFg = state.ledgerConflictsOnly ? p.bgVoid : p.stateError;
                const ImVec2 pillPos = ImGui::GetCursorScreenPos();

                ImGui::PushStyleColor(ImGuiCol_Button, pillBg);
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Theme::WithAlpha(p.stateError, state.ledgerConflictsOnly ? 0.90f : 0.35f));
                ImGui::PushStyleColor(ImGuiCol_ButtonActive, p.stateError);
                ImGui::PushStyleColor(ImGuiCol_Text, pillFg);
                if (ImGui::SmallButton(pillLabel.c_str()))
                {
                    state.ledgerConflictsOnly = !state.ledgerConflictsOnly;
                    state.RequestFrames();
                }
                ImGui::PopStyleColor(4);

                const float iconSz = 13.0f * scale;
                const ImVec2 iconMin(pillPos.x + 4.0f * scale, pillPos.y + 3.0f * scale);
                state.iconAtlas.DrawIcon(
                    dl,
                    UiIcon::Warning,
                    iconMin,
                    ImVec2(iconMin.x + iconSz, iconMin.y + iconSz),
                    Theme::ToU32(pillFg));
            }

            if (showModuleChip)
            {
                if (showConflictPill)
                {
                    ImGui::SameLine();
                }
                const std::string chipText = std::string(App::LocalizedModuleName(state, state.ledgerModuleFilter)) + "  x###ClearModFilter";

                ImGui::PushStyleColor(ImGuiCol_Button, Theme::WithAlpha(p.fgPrimary, 0.22f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Theme::WithAlpha(p.fgPrimary, 0.35f));
                ImGui::PushStyleColor(ImGuiCol_ButtonActive, p.fgPrimary);
                ImGui::PushStyleColor(ImGuiCol_Text, p.fgPrimary);
                if (ImGui::SmallButton(chipText.c_str()))
                {
                    state.ledgerModuleFilter.clear();
                    state.RequestFrames();
                }
                ImGui::PopStyleColor(4);
            }
        }

        ImGui::Separator();

        // Scrollable list of module groups and shortcut rows.
        ImGui::BeginChild("ShortcutLedgerScroll", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None);
        ImDrawList* listDl = ImGui::GetWindowDrawList();

        const std::string needleLower = ToLowerAscii(state.ledgerFilterBuf.data());
        int renderedGroups = 0;

        for (const auto& mod : catalog)
        {
            if (!state.ledgerModuleFilter.empty() && state.ledgerModuleFilter != mod.settingsKey)
            {
                continue;
            }

            const std::string modNameUtf8 = App::LocalizedModuleName(state, mod.settingsKey);
            const std::vector<size_t> rowIndices = GetShortcutRowIndicesForModule(mod.settingsKey);

            // Determine matching rows for this module.
            std::vector<size_t> visibleRows;
            visibleRows.reserve(rowIndices.size());
            for (const size_t rIdx : rowIndices)
            {
                if (rIdx >= allRows.size() || rIdx >= state.shortcutRowStates.size())
                {
                    continue;
                }
                if (RowMatchesFilter(state, allRows[rIdx], state.shortcutRowStates[rIdx], modNameUtf8, needleLower, state.ledgerConflictsOnly))
                {
                    visibleRows.push_back(rIdx);
                }
            }

            const bool isZeroShortcutModule = rowIndices.empty();
            const bool zeroMatches = isZeroShortcutModule &&
                !state.ledgerConflictsOnly &&
                ContainsCaseInsensitive(modNameUtf8, needleLower);

            if (visibleRows.empty() && !zeroMatches)
            {
                continue;
            }

            ++renderedGroups;
            const bool isInstalled = App::IsModuleInstalled(state, mod.settingsKey);
            const bool isEnabled = App::IsModuleEnabled(state, mod.settingsKey);

            if (!state.scrollToModuleKey.empty() && state.scrollToModuleKey == mod.settingsKey)
            {
                ImGui::SetScrollHereY(0.0f);
                state.scrollToModuleKey.clear();
            }

            ImGui::PushID(WideToUtf8(mod.settingsKey).c_str());

            // Module group header.
            const ImVec2 groupPos = ImGui::GetCursorScreenPos();
            const float iconSize = 18.0f * scale;
            const float headerH = 24.0f * scale;
            const float availW = ImGui::GetContentRegionAvail().x;

            listDl->AddRectFilled(
                groupPos,
                ImVec2(groupPos.x + availW, groupPos.y + headerH),
                Theme::ToU32(p.bgRaised),
                2.0f * scale);

            state.iconAtlas.DrawModuleIcon(
                listDl,
                mod,
                ImVec2(groupPos.x + 5.0f * scale, groupPos.y + (headerH - iconSize) * 0.5f),
                ImVec2(groupPos.x + 5.0f * scale + iconSize, groupPos.y + (headerH + iconSize) * 0.5f),
                false,
                isInstalled);

            std::string upperName = modNameUtf8;
            for (char& ch : upperName)
            {
                ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
            }

            ImFont* font = state.fonts.Body();
            const float fontSize = ImGui::GetFontSize();
            const ImVec2 nameSz = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, upperName.c_str());
            listDl->AddText(
                font,
                fontSize,
                ImVec2(std::floor(groupPos.x + 10.0f * scale + iconSize), std::floor(groupPos.y + (headerH - nameSz.y) * 0.5f)),
                Theme::ToU32(isInstalled ? (isEnabled ? p.fgHot : p.fgMid) : p.fgMid, isInstalled ? 1.0f : 0.6f),
                upperName.c_str());

            const char* pipText = !isInstalled ? state.Tr("ledger.pip_not_installed") : (isEnabled ? state.Tr("ledger.pip_on") : state.Tr("ledger.pip_off"));
            const ImVec4 pipColor = !isInstalled ? p.stateWarn : (isEnabled ? p.fgPrimary : p.fgMid);
            const float pipFontSize = std::max(10.0f, fontSize * 0.78f);
            const ImVec2 pipSz = font->CalcTextSizeA(pipFontSize, FLT_MAX, 0.0f, pipText);
            listDl->AddText(
                font,
                pipFontSize,
                ImVec2(std::floor(groupPos.x + availW - pipSz.x - 6.0f * scale), std::floor(groupPos.y + (headerH - pipSz.y) * 0.5f)),
                Theme::ToU32(pipColor),
                pipText);

            ImGui::Dummy(ImVec2(availW, headerH));

            if (zeroMatches)
            {
                ImGui::PushStyleColor(ImGuiCol_Text, Theme::WithAlpha(p.fgMid, 0.65f));
                ImGui::Indent(10.0f * scale);
                ImGui::TextUnformatted(state.Tr("ledger.no_shortcuts"));
                ImGui::Unindent(10.0f * scale);
                ImGui::PopStyleColor();
                ImGui::Spacing();
                ImGui::PopID();
                continue;
            }

            const float rowAlpha = !isInstalled ? 0.48f : (isEnabled ? 1.0f : 0.62f);
            ImGui::PushStyleVar(ImGuiStyleVar_Alpha, rowAlpha);
            ImGui::BeginDisabled(!isInstalled);

            for (const size_t rowIndex : visibleRows)
            {
                const ShortcutRowDescriptor& rowDesc = allRows[rowIndex];
                const ShortcutRowState& rowState = state.shortcutRowStates[rowIndex];
                const std::string actionUtf8 = App::LocalizedShortcutLabel(state, rowDesc);

                ImGui::PushID(static_cast<int>(rowIndex));
                ImGui::Indent(6.0f * scale);

                if (rowDesc.kind == ShortcutRowKind::Chord)
                {
                    const bool isCapturing = state.hotkeyCapture.IsCapturingRow(rowIndex);
                    const bool hasInternal = !rowState.internalConflictRows.empty();
                    const bool hasSystem = rowState.systemConflict;

                    // Line 1: action label + conflict badge icon.
                    ImGui::PushStyleColor(ImGuiCol_Text, rowState.writeError ? p.stateError : p.fgMid);
                    ImGui::TextUnformatted(actionUtf8.c_str());
                    ImGui::PopStyleColor();

                    if (hasInternal || hasSystem)
                    {
                        const float warnSize = 14.0f * scale;
                        ImGui::SameLine();
                        const ImVec2 warnPos = ImGui::GetCursorScreenPos();
                        ImGui::Dummy(ImVec2(warnSize, warnSize));
                        const ImVec4 warnCol = hasInternal ? p.stateError : p.stateWarn;
                        state.iconAtlas.DrawIcon(
                            listDl,
                            UiIcon::Warning,
                            ImVec2(warnPos.x, warnPos.y + 1.0f * scale),
                            ImVec2(warnPos.x + warnSize, warnPos.y + 1.0f * scale + warnSize),
                            Theme::ToU32(warnCol));
                        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                        {
                            const std::string tip = FormatConflictTooltip(state, rowState, allRows);
                            ImGui::SetTooltip("%s", tip.c_str());
                        }
                    }

                    // Line 2: clickable keycap chip row.
                    const float btnW = std::max(80.0f * scale, ImGui::GetContentRegionAvail().x - 6.0f * scale);
                    const float btnH = 28.0f * scale;
                    const ImVec2 boxMin = ImGui::GetCursorScreenPos();
                    const ImVec2 boxMax(boxMin.x + btnW, boxMin.y + btnH);
                    const bool clicked = ImGui::InvisibleButton("##ChordBtn", ImVec2(btnW, btnH));
                    const bool hovered = ImGui::IsItemHovered();
                    const bool focused = ImGui::IsItemFocused();

                    DrawKeycapChipRow(
                        listDl,
                        state,
                        rowState.chips,
                        boxMin,
                        boxMax,
                        isCapturing,
                        hovered,
                        focused,
                        hasInternal,
                        hasSystem,
                        isInstalled);

                    if (clicked && isInstalled)
                    {
                        if (isCapturing)
                        {
                            state.hotkeyCapture.Cancel();
                            App::PlayUiSound(state, PowerToys::Sound::SoundId::UiCancel);
                        }
                        else
                        {
                            App::StartHotkeyCapture(state, rowIndex);
                        }
                    }

                    if (isInstalled && ImGui::BeginPopupContextItem("ChordCtx"))
                    {
                        if (ImGui::MenuItem(state.i18n.Label("ledger.ctx_reset_default", "ResetDefault").c_str()))
                        {
                            if (state.hotkeyCapture.IsCapturingRow(rowIndex))
                            {
                                state.hotkeyCapture.Cancel();
                            }
                            App::CommitChordEdit(state, rowIndex, rowDesc.defaultChord);
                        }
                        if (ImGui::MenuItem(state.i18n.Label("ledger.ctx_clear", "ClearChord").c_str()))
                        {
                            if (state.hotkeyCapture.IsCapturingRow(rowIndex))
                            {
                                state.hotkeyCapture.Cancel();
                            }
                            App::CommitChordEdit(state, rowIndex, HotkeyChord{});
                        }
                        ImGui::EndPopup();
                    }

                    if (hovered && !isCapturing)
                    {
                        if (hasInternal || hasSystem)
                        {
                            const std::string tip = FormatConflictTooltip(state, rowState, allRows);
                            ImGui::SetTooltip("%s", tip.c_str());
                        }
                    }
                }
                else if (rowDesc.kind == ShortcutRowKind::Enum)
                {
                    ImGui::PushStyleColor(ImGuiCol_Text, p.fgMid);
                    ImGui::TextUnformatted(actionUtf8.c_str());
                    ImGui::PopStyleColor();

                    const std::string currentLabel = App::LocalizedEnumOption(state, rowDesc, rowState.intValue);

                    ImGui::SetNextItemWidth(std::max(100.0f * scale, ImGui::GetContentRegionAvail().x - 6.0f * scale));
                    if (ImGui::BeginCombo("##EnumCombo", currentLabel.c_str()))
                    {
                        for (const auto& opt : rowDesc.enumOptions)
                        {
                            const bool selected = (opt.value == rowState.intValue);
                            const std::string optLabel = App::LocalizedEnumOption(state, rowDesc, opt.value);
                            if (ImGui::Selectable(optLabel.c_str(), selected))
                            {
                                App::CommitEnumEdit(state, rowIndex, opt.value);
                            }
                            if (selected)
                            {
                                ImGui::SetItemDefaultFocus();
                            }
                        }
                        ImGui::EndCombo();
                    }
                }
                else if (rowDesc.kind == ShortcutRowKind::Bool)
                {
                    bool val = rowState.boolValue;
                    if (ImGui::Checkbox(actionUtf8.c_str(), &val))
                    {
                        App::CommitBoolEdit(state, rowIndex, val);
                    }
                }

                ImGui::Unindent(6.0f * scale);
                ImGui::PopID();
                ImGui::Dummy(ImVec2(0.0f, 3.0f * scale));
            }

            ImGui::EndDisabled();
            ImGui::PopStyleVar();
            ImGui::Spacing();
            ImGui::PopID();
        }

        if (renderedGroups == 0)
        {
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Text, p.fgMid);
            ImGui::TextUnformatted(state.Tr("ledger.no_matches"));
            ImGui::PopStyleColor();
        }

        ImGui::EndChild();
        ImGui::EndChild();
    }
}
