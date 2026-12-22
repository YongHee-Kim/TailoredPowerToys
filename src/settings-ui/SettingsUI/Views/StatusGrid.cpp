#include "pch.h"

#include "Views/Views.h"
#include "App.h"
#include "GridLayout.h"
#include "IconAtlas.h"
#include "JsonDoc.h"
#include "Theme.h"

namespace SettingsGui::Views
{
    namespace
    {
        constexpr const char* kTileDragPayloadType = "TPT_TILE";

        void AddDashedLine(
            ImDrawList* dl,
            const ImVec2& a,
            const ImVec2& b,
            ImU32 color,
            float thickness,
            float dashLen,
            float gapLen)
        {
            const float dx = b.x - a.x;
            const float dy = b.y - a.y;
            const float dist = std::hypot(dx, dy);
            if (dist < 1.0f)
            {
                return;
            }
            const float ux = dx / dist;
            const float uy = dy / dist;
            const float step = std::max(1.0f, dashLen + gapLen);

            for (float t = 0.0f; t < dist; t += step)
            {
                const float tEnd = std::min(dist, t + dashLen);
                dl->AddLine(
                    ImVec2(a.x + ux * t, a.y + uy * t),
                    ImVec2(a.x + ux * tEnd, a.y + uy * tEnd),
                    color,
                    thickness);
            }
        }

        void AddDashedRect(
            ImDrawList* dl,
            const ImVec2& rMin,
            const ImVec2& rMax,
            ImU32 color,
            float thickness,
            float dashLen,
            float gapLen)
        {
            const ImVec2 tr(rMax.x, rMin.y);
            const ImVec2 bl(rMin.x, rMax.y);
            AddDashedLine(dl, rMin, tr, color, thickness, dashLen, gapLen);
            AddDashedLine(dl, tr, rMax, color, thickness, dashLen, gapLen);
            AddDashedLine(dl, rMax, bl, color, thickness, dashLen, gapLen);
            AddDashedLine(dl, bl, rMin, color, thickness, dashLen, gapLen);
        }

        std::string ToUpperAscii(std::string_view input)
        {
            std::string out;
            out.reserve(input.size());
            for (const unsigned char ch : input)
            {
                out.push_back(static_cast<char>(std::toupper(ch)));
            }
            return out;
        }

        void DrawTileContent(
            ImDrawList* dl,
            const AppState& state,
            int slotIndex,
            const ImVec2& tileMin,
            const ImVec2& tileMax,
            bool hovered,
            bool isFocused,
            bool isGhost,
            float alphaMul)
        {
            const auto& p = Theme::GetOverseerPalette();
            const float scale = state.GetDpiScale();
            const float rounding = 2.0f * scale;
            const ModuleSlotInfo& slot = state.slots[static_cast<size_t>(slotIndex)];
            const bool isInstalled = slot.built;
            const bool isOn = isInstalled && slot.enabled;
            const bool hasError = state.slotWriteError[static_cast<size_t>(slotIndex)];

            if (isOn && !isGhost)
            {
                // Subtle 2 px outer glow at 25% alpha.
                dl->AddRect(
                    ImVec2(tileMin.x - 2.0f * scale, tileMin.y - 2.0f * scale),
                    ImVec2(tileMax.x + 2.0f * scale, tileMax.y + 2.0f * scale),
                    Theme::ToU32(p.fgPrimary, 0.25f * alphaMul),
                    rounding + 2.0f * scale,
                    0,
                    2.0f * scale);
            }

            if (isOn)
            {
                dl->AddRectFilled(tileMin, tileMax, Theme::ToU32(hovered ? p.fgHot : p.fgPrimary, alphaMul), rounding);
                dl->AddRect(tileMin, tileMax, Theme::ToU32(hasError ? p.stateError : p.fgHot, alphaMul), rounding, 0, (hasError ? 2.0f : 1.0f) * scale);
            }
            else if (isInstalled)
            {
                dl->AddRectFilled(tileMin, tileMax, Theme::ToU32(p.bgRaised, alphaMul), rounding);
                dl->AddRect(
                    tileMin,
                    tileMax,
                    Theme::ToU32(hasError ? p.stateError : (hovered ? p.fgPrimary : p.lineDim), alphaMul),
                    rounding,
                    0,
                    (hasError ? 2.0f : 1.0f) * scale);
            }
            else
            {
                dl->AddRectFilled(tileMin, tileMax, Theme::ToU32(p.bgPanel, alphaMul), rounding);
                AddDashedRect(
                    dl,
                    tileMin,
                    tileMax,
                    Theme::ToU32(hasError ? p.stateError : p.lineDim, alphaMul),
                    (hasError ? 2.0f : 1.0f) * scale,
                    6.0f * scale,
                    4.0f * scale);
            }

            if (isFocused && !isGhost)
            {
                dl->AddRect(
                    ImVec2(tileMin.x - 2.0f * scale, tileMin.y - 2.0f * scale),
                    ImVec2(tileMax.x + 2.0f * scale, tileMax.y + 2.0f * scale),
                    Theme::ToU32(p.fgHot),
                    rounding + 1.0f * scale,
                    0,
                    2.0f * scale);
            }

            const float tileW = std::max(1.0f, tileMax.x - tileMin.x);
            const float tileH = std::max(1.0f, tileMax.y - tileMin.y);
            const float padX = 6.0f * scale;
            const float innerW = std::max(1.0f, tileW - padX * 2.0f);
            const float centerX = tileMin.x + tileW * 0.5f;

            dl->PushClipRect(tileMin, tileMax, true);

            const float iconSize = std::clamp(std::floor(tileH * 0.34f), 26.0f * scale, 54.0f * scale);
            ImFont* font = state.fonts.Body();
            const float nameFontSize = std::clamp(ImGui::GetFontSize() * (tileW < 120.0f * scale ? 0.80f : 0.90f), 10.0f, ImGui::GetFontSize());
            const float statusFontSize = std::max(9.0f, nameFontSize * 0.84f);

            const std::string nameUpper = ToUpperAscii(state.displayNamesUtf8[static_cast<size_t>(slotIndex)]);
            const ImVec2 nameSize = font->CalcTextSizeA(nameFontSize, innerW, innerW, nameUpper.c_str());

            const char* statusText = isInstalled
                ? (isOn ? state.Tr("grid.status_online") : state.Tr("grid.status_offline"))
                : state.Tr("grid.status_not_installed");
            const ImVec2 statusSize = font->CalcTextSizeA(statusFontSize, FLT_MAX, 0.0f, statusText);

            const float gap1 = 6.0f * scale;
            const float gap2 = 4.0f * scale;
            const float totalH = iconSize + gap1 + nameSize.y + gap2 + statusSize.y;
            float cursorY = tileMin.y + std::max(5.0f * scale, (tileH - totalH) * 0.5f);

            const ImVec2 iconMin(std::floor(centerX - iconSize * 0.5f), std::floor(cursorY));
            const ImVec2 iconMax(iconMin.x + iconSize, iconMin.y + iconSize);
            state.iconAtlas.DrawModuleIcon(dl, slot.atlasIndex, slot.accent, iconMin, iconMax, isOn, isInstalled);
            cursorY += iconSize + gap1;

            const ImU32 nameColor = isInstalled
                ? (isOn ? Theme::ToU32(p.bgVoid, alphaMul) : Theme::ToU32(hovered ? p.fgHot : p.fgMid, alphaMul))
                : Theme::ToU32(p.fgMid, 0.55f * alphaMul);

            const float nameX = tileMin.x + std::max(padX, (tileW - std::min(nameSize.x, innerW)) * 0.5f);
            dl->AddText(
                font,
                nameFontSize,
                ImVec2(std::floor(nameX), std::floor(cursorY)),
                nameColor,
                nameUpper.c_str(),
                nullptr,
                innerW);
            cursorY += nameSize.y + gap2;

            const ImU32 statusColor = isInstalled
                ? (isOn ? Theme::ToU32(p.bgVoid, alphaMul) : Theme::ToU32(p.fgMid, alphaMul))
                : Theme::ToU32(p.stateWarn, alphaMul);

            dl->AddText(
                font,
                statusFontSize,
                ImVec2(std::floor(centerX - std::min(statusSize.x, innerW) * 0.5f), std::floor(cursorY)),
                statusColor,
                statusText,
                nullptr,
                innerW);

            // Error pip indicator in upper-right corner.
            if (hasError && !isGhost)
            {
                const float pipSize = 14.0f * scale;
                const ImVec2 pipMin(tileMax.x - pipSize - 4.0f * scale, tileMin.y + 4.0f * scale);
                state.iconAtlas.DrawIcon(
                    dl,
                    UiIcon::Hazard,
                    pipMin,
                    ImVec2(pipMin.x + pipSize, pipMin.y + pipSize),
                    Theme::ToU32(p.stateError));
            }

            dl->PopClipRect();
        }

        void RenderTileContextMenu(AppState& state, int slotIndex)
        {
            const ModuleSlotInfo& slot = state.slots[static_cast<size_t>(slotIndex)];
            if (!slot.occupied)
            {
                return;
            }

            const auto& p = Theme::GetOverseerPalette();
            const float scale = state.GetDpiScale();
            const bool isInstalled = slot.built;

            const std::string toggleLabel = slot.enabled
                ? state.i18n.Label("grid.ctx_turn_off", "ToggleTile")
                : state.i18n.Label("grid.ctx_turn_on", "ToggleTile");
            if (ImGui::MenuItem(toggleLabel.c_str(), nullptr, false, isInstalled))
            {
                App::ToggleModuleSlot(state, slotIndex);
            }

            if (ImGui::MenuItem(state.i18n.Label("grid.ctx_show_shortcuts", "ShowShortcuts").c_str()))
            {
                state.ledgerModuleFilter = slot.settingsKey;
                state.scrollToModuleKey = slot.settingsKey;
                state.ledgerConflictsOnly = false;
                state.RequestFrames();
            }

            ImGui::Separator();

            if (ImGui::BeginMenu(state.i18n.Label("grid.ctx_move_to", "MoveTo").c_str()))
            {
                const float cellPx = 28.0f * scale;
                for (int r = 0; r < kGridRows; ++r)
                {
                    for (int c = 0; c < kGridCols; ++c)
                    {
                        if (c > 0)
                        {
                            ImGui::SameLine();
                        }
                        const int targetSlot = r * kGridCols + c;
                        const bool isCurrent = (targetSlot == slotIndex);
                        char label[16]{};
                        std::snprintf(label, sizeof(label), "%d##mt%d", targetSlot + 1, targetSlot);

                        if (isCurrent)
                        {
                            ImGui::PushStyleColor(ImGuiCol_Button, p.fgPrimary);
                            ImGui::PushStyleColor(ImGuiCol_Text, p.bgVoid);
                        }
                        if (ImGui::Button(label, ImVec2(cellPx, cellPx)) && !isCurrent)
                        {
                            App::SwapSlotsAndPersist(state, slotIndex, targetSlot);
                            state.focusedSlot = targetSlot;
                            ImGui::CloseCurrentPopup();
                        }
                        if (isCurrent)
                        {
                            ImGui::PopStyleColor(2);
                        }
                        if (ImGui::IsItemHovered())
                        {
                            const auto& tgt = state.slots[static_cast<size_t>(targetSlot)];
                            const std::string slotNum = std::to_string(targetSlot + 1);
                            const std::string_view slotName = tgt.occupied
                                ? std::string_view(state.displayNamesUtf8[static_cast<size_t>(targetSlot)])
                                : std::string_view(state.Tr("grid.ctx_slot_empty"));
                            ImGui::SetTooltip("%s", state.i18n.Format("grid.ctx_slot_tooltip", { slotNum, slotName }).c_str());
                        }
                    }
                }
                ImGui::EndMenu();
            }

            if (ImGui::MenuItem(state.i18n.Label("grid.ctx_reset_position", "ResetPos").c_str()))
            {
                App::ResetModuleSlotToDefault(state, slot.settingsKey);
            }

            ImGui::Separator();

            if (ImGui::MenuItem(state.i18n.Label("grid.ctx_open_module_settings", "OpenModJson").c_str()))
            {
                App::OpenModuleSettingsJson(state, slot.settingsKey);
            }

            if (App::DoesModuleLogFolderExist(slot.settingsKey))
            {
                if (ImGui::MenuItem(state.i18n.Label("grid.ctx_open_module_logs", "OpenModLogs").c_str()))
                {
                    App::OpenModuleLogFolder(state, slot.settingsKey);
                }
            }
        }
    }

    void RenderStatusGrid(AppState& state)
    {
        const auto& p = Theme::GetOverseerPalette();
        const float scale = state.GetDpiScale();

        ImGui::BeginChild("RightStatusPanel", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders);

        // Header: STATUS + <built> / 14 INSTALLED.
        ImGui::PushFont(state.fonts.Display());
        ImGui::PushStyleColor(ImGuiCol_Text, p.fgPrimary);
        ImGui::TextUnformatted(state.Tr("grid.header"));
        ImGui::PopStyleColor();
        ImGui::PopFont();

        const int builtCount = CountBuiltModules(state.slots);
        const std::string builtStr = std::to_string(builtCount);
        const std::string totalStr = std::to_string(kModuleCount);
        const std::string summaryStr = state.i18n.Format("grid.installed_summary", { builtStr, totalStr });
        const ImVec2 summarySize = ImGui::CalcTextSize(summaryStr.c_str());
        ImGui::SameLine(std::max(120.0f * scale, ImGui::GetWindowWidth() - summarySize.x - 16.0f * scale));
        ImGui::PushStyleColor(ImGuiCol_Text, p.fgMid);
        ImGui::TextUnformatted(summaryStr.c_str());
        ImGui::PopStyleColor();

        ImGui::Separator();

        // Scrollable area containing the centered 4x4 grid of identical-size square tiles.
        ImGui::BeginChild("StatusGridScroll", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None);

        const bool gridFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);
        const bool canHandleKeys =
            gridFocused &&
            !ImGui::GetIO().WantTextInput &&
            !state.hotkeyCapture.IsActive() &&
            !state.aboutOpen &&
            !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);

        if (canHandleKeys)
        {
            const bool ctrl = ImGui::GetIO().KeyCtrl;
            int row = state.focusedSlot / kGridCols;
            int col = state.focusedSlot % kGridCols;
            int targetRow = row;
            int targetCol = col;
            bool movePressed = false;

            if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow, true)) { --targetCol; movePressed = true; }
            else if (ImGui::IsKeyPressed(ImGuiKey_RightArrow, true)) { ++targetCol; movePressed = true; }
            else if (ImGui::IsKeyPressed(ImGuiKey_UpArrow, true)) { --targetRow; movePressed = true; }
            else if (ImGui::IsKeyPressed(ImGuiKey_DownArrow, true)) { ++targetRow; movePressed = true; }

            if (movePressed && targetRow >= 0 && targetRow < kGridRows && targetCol >= 0 && targetCol < kGridCols)
            {
                const int targetSlot = targetRow * kGridCols + targetCol;
                if (ctrl)
                {
                    App::SwapSlotsAndPersist(state, state.focusedSlot, targetSlot);
                }
                state.focusedSlot = targetSlot;
                state.RequestFrames();
            }

            if (ImGui::IsKeyPressed(ImGuiKey_Space, false) || ImGui::IsKeyPressed(ImGuiKey_Enter, false))
            {
                if (state.slots[static_cast<size_t>(state.focusedSlot)].occupied)
                {
                    App::ToggleModuleSlot(state, state.focusedSlot);
                }
            }

            if (ImGui::IsKeyPressed(ImGuiKey_Menu, false) ||
                (ImGui::GetIO().KeyShift && ImGui::IsKeyPressed(ImGuiKey_F10, false)))
            {
                if (state.slots[static_cast<size_t>(state.focusedSlot)].occupied)
                {
                    state.pendingContextMenuSlot = state.focusedSlot;
                    state.RequestFrames();
                }
            }
        }

        const ImVec2 avail = ImGui::GetContentRegionAvail();
        const float gap = std::floor(10.0f * scale);
        const float minSide = std::floor(88.0f * scale);
        const float maxByW = std::floor((avail.x - gap * static_cast<float>(kGridCols - 1) - 8.0f * scale) / static_cast<float>(kGridCols));
        const float maxByH = std::floor((avail.y - gap * static_cast<float>(kGridRows - 1) - 8.0f * scale) / static_cast<float>(kGridRows));
        const float side = std::max(minSide, std::min(maxByW, maxByH));
        const ImVec2 tileSize(side, side);

        const float gridW = side * static_cast<float>(kGridCols) + gap * static_cast<float>(kGridCols - 1);
        const float gridH = side * static_cast<float>(kGridRows) + gap * static_cast<float>(kGridRows - 1);
        const float startOffsetX = std::max(4.0f * scale, std::floor((avail.x - gridW) * 0.5f));
        const float startOffsetY = std::max(4.0f * scale, std::floor((avail.y - gridH) * 0.5f));

        const ImVec2 origin = ImGui::GetCursorScreenPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        int hoveredSlotThisFrame = -1;

        // Reserve total scrollable bounding box for the centered 4x4 grid.
        ImGui::Dummy(ImVec2(startOffsetX + gridW + 4.0f * scale, startOffsetY + gridH + 4.0f * scale));

        for (int i = 0; i < kGridSlotCount; ++i)
        {
            const int row = i / kGridCols;
            const int col = i % kGridCols;
            const ImVec2 tileMin(
                std::floor(origin.x + startOffsetX + static_cast<float>(col) * (side + gap)),
                std::floor(origin.y + startOffsetY + static_cast<float>(row) * (side + gap)));
            const ImVec2 tileMax(tileMin.x + side, tileMin.y + side);

            const ModuleSlotInfo& slot = state.slots[static_cast<size_t>(i)];
            ImGui::PushID(i);
            ImGui::SetCursorScreenPos(tileMin);

            const bool clicked = ImGui::InvisibleButton("##tile", tileSize);
            const bool hovered = ImGui::IsItemHovered();
            const bool activated = ImGui::IsItemActivated();

            if (hovered && slot.occupied)
            {
                hoveredSlotThisFrame = i;
            }

            if (activated)
            {
                state.pressedSlot = i;
                state.draggedThisPress = false;
                state.focusedSlot = i;
            }

            if (slot.occupied)
            {
                if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip))
                {
                    if (!state.draggedThisPress)
                    {
                        state.draggedThisPress = true;
                        state.tileDragActive = true;
                        state.dragSourceSlot = i;
                        App::PlayUiSound(state, PowerToys::Sound::SoundId::UiDragPickup);
                    }
                    ImGui::SetDragDropPayload(kTileDragPayloadType, &i, sizeof(i));

                    // Render translucent ghost tile on foreground draw list.
                    const ImVec2 mouse = ImGui::GetIO().MousePos;
                    const ImVec2 ghostMin(mouse.x - side * 0.5f, mouse.y - side * 0.5f);
                    const ImVec2 ghostMax(ghostMin.x + side, ghostMin.y + side);
                    DrawTileContent(ImGui::GetForegroundDrawList(), state, i, ghostMin, ghostMax, true, false, true, 0.80f);

                    ImGui::EndDragDropSource();
                }

                // Draw tile content (dim source slightly while being dragged).
                const float tileAlpha = (state.tileDragActive && state.dragSourceSlot == i) ? 0.40f : 1.0f;
                const bool showFocus = gridFocused && state.focusedSlot == i;
                DrawTileContent(dl, state, i, tileMin, tileMax, hovered, showFocus, false, tileAlpha);

                if (clicked && !state.draggedThisPress)
                {
                    App::ToggleModuleSlot(state, i);
                }

                if (state.pendingContextMenuSlot == i)
                {
                    ImGui::OpenPopup("TileContextMenu");
                    state.pendingContextMenuSlot = -1;
                }

                if (ImGui::BeginPopupContextItem("TileContextMenu"))
                {
                    RenderTileContextMenu(state, i);
                    ImGui::EndPopup();
                }

                if (hovered && !state.tileDragActive)
                {
                    ImGui::BeginTooltip();
                    ImGui::PushStyleColor(ImGuiCol_Text, p.fgPrimary);
                    ImGui::TextUnformatted(state.displayNamesUtf8[static_cast<size_t>(i)].c_str());
                    ImGui::PopStyleColor();

                    ImGui::PushStyleColor(ImGuiCol_Text, p.fgHot);
                    ImGui::TextWrapped("%s", state.descriptionsUtf8[static_cast<size_t>(i)].c_str());
                    ImGui::PopStyleColor();

                    ImGui::Spacing();
                    ImGui::PushStyleColor(ImGuiCol_Text, p.fgMid);
                    ImGui::TextUnformatted(state.i18n.Format("grid.tooltip_shortcuts", { state.shortcutSummariesUtf8[static_cast<size_t>(i)] }).c_str());
                    const char* statusWord = slot.built
                        ? (slot.enabled ? state.Tr("grid.tooltip_online") : state.Tr("grid.tooltip_offline"))
                        : state.Tr("grid.tooltip_not_installed");
                    ImGui::TextUnformatted(state.i18n.Format("grid.tooltip_status", { statusWord }).c_str());
                    ImGui::PopStyleColor();

                    if (state.slotWriteError[static_cast<size_t>(i)])
                    {
                        ImGui::PushStyleColor(ImGuiCol_Text, p.stateError);
                        ImGui::TextWrapped("%s", state.i18n.Format("grid.tooltip_error", { state.slotWriteErrorMsg[static_cast<size_t>(i)] }).c_str());
                        ImGui::PopStyleColor();
                    }
                    ImGui::EndTooltip();
                }
            }
            else
            {
                // Empty slot: faint dotted outline (drop target only).
                dl->AddRectFilled(tileMin, tileMax, Theme::ToU32(p.bgPanel, 0.45f), 2.0f * scale);
                AddDashedRect(dl, tileMin, tileMax, Theme::ToU32(p.lineDim, 0.55f), 1.0f * scale, 2.0f * scale, 4.0f * scale);

                if (gridFocused && state.focusedSlot == i)
                {
                    dl->AddRect(
                        ImVec2(tileMin.x - 1.5f * scale, tileMin.y - 1.5f * scale),
                        ImVec2(tileMax.x + 1.5f * scale, tileMax.y + 1.5f * scale),
                        Theme::ToU32(p.fgHot),
                        2.0f * scale,
                        0,
                        1.5f * scale);
                }
            }

            if (ImGui::BeginDragDropTarget())
            {
                if (const ImGuiPayload* peek = ImGui::AcceptDragDropPayload(kTileDragPayloadType, ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect))
                {
                    if (peek->DataSize == sizeof(int))
                    {
                        AddDashedRect(dl, tileMin, tileMax, Theme::ToU32(p.fgHot), 2.0f * scale, 7.0f * scale, 4.0f * scale);
                    }
                }
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kTileDragPayloadType, ImGuiDragDropFlags_AcceptNoDrawDefaultRect))
                {
                    if (payload->DataSize == sizeof(int))
                    {
                        const int srcIndex = *static_cast<const int*>(payload->Data);
                        if (srcIndex != i)
                        {
                            App::SwapSlotsAndPersist(state, srcIndex, i);
                            state.focusedSlot = i;
                        }
                    }
                }
                ImGui::EndDragDropTarget();
            }

            ImGui::PopID();
        }

        if (ImGui::GetDragDropPayload() == nullptr)
        {
            if (state.tileDragActive)
            {
                state.tileDragActive = false;
                state.dragSourceSlot = -1;
            }
            if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
            {
                state.draggedThisPress = false;
                state.pressedSlot = -1;
            }
        }

        if (hoveredSlotThisFrame != state.lastHoveredSlot)
        {
            state.lastHoveredSlot = hoveredSlotThisFrame;
            if (hoveredSlotThisFrame >= 0 && !state.tileDragActive)
            {
                App::PlayHoverTick(state);
            }
        }

        ImGui::EndChild();
        ImGui::EndChild();
    }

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

        const ImVec2 bMax(viewport->Pos.x + viewport->Size.x - 18.0f * scale, viewport->Pos.y + viewport->Size.y - 18.0f * scale);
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
