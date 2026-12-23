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
        using PowerToys::Sound::SoundId;

        void MainMenuItems(AppState& state)
        {
            const float scale = state.GetDpiScale();
            const auto& i18n = state.i18n;

            if (ImGui::MenuItem(i18n.Label("menu.open_settings_json", "OpenSettingsJson").c_str()))
            {
                App::OpenSettingsJsonInEditor(state);
                state.RequestFrames();
            }

            if (ImGui::MenuItem(i18n.Label("menu.open_settings_folder", "OpenSettingsFolder").c_str()))
            {
                App::OpenSettingsFolder(state);
                state.RequestFrames();
            }

            if (ImGui::BeginMenu(i18n.Label("menu.appearance", "MenuAppearance").c_str()))
            {
                if (ImGui::BeginMenu(i18n.Label("menu.color_scheme", "MenuColorScheme").c_str()))
                {
                    using Overseer::Preference;
                    constexpr std::array<std::pair<const char*, Preference>, 3> kChoices{ {
                        { "menu.color_scheme_system", Preference::System },
                        { "menu.color_scheme_light", Preference::Light },
                        { "menu.color_scheme_dark", Preference::Dark },
                    } };
                    for (const auto& [key, preference] : kChoices)
                    {
                        if (ImGui::MenuItem(i18n.Label(key, key).c_str(), nullptr, state.colorScheme == preference) && state.colorScheme != preference)
                        {
                            App::ApplyColorScheme(state, preference);
                        }
                    }
                    ImGui::EndMenu();
                }

                if (ImGui::MenuItem(i18n.Label("menu.boot_splash", "BootSplash").c_str(), nullptr, &state.uiState.bootSplash))
                {
                    App::ScheduleUiStateSave(state);
                    state.RequestFrames();
                }

                ImGui::Separator();

                if (ImGui::MenuItem(i18n.Label("menu.sound_effects", "SoundEffects").c_str(), nullptr, &state.uiState.sound))
                {
                    state.soundPlayer.SetMuted(!state.uiState.sound);
                    App::ScheduleUiStateSave(state);
                    if (state.uiState.sound)
                    {
                        App::PlayUiSound(state, SoundId::UiMenuOpen);
                    }
                    state.RequestFrames();
                }

                int volume = state.uiState.volume;
                const bool volumeChanged = Views::Widgets::Slider("##VolumeSlider", &volume, 0, 100, 160.0f * scale, scale);
                const bool volumeReleased = ImGui::IsItemDeactivatedAfterEdit();
                ImGui::SameLine();
                ImGui::AlignTextToFramePadding();
                ImGui::Text("%s %d%%", state.Tr("menu.volume"), volume);
                if (volumeChanged)
                {
                    state.uiState.volume = std::clamp(volume, 0, 100);
                    state.soundPlayer.SetVolume(static_cast<float>(state.uiState.volume) / 100.0f);
                    App::ScheduleUiStateSave(state);
                    state.RequestFrames();
                }
                if (volumeReleased && state.uiState.sound)
                {
                    App::PlayUiSound(state, SoundId::UiHoverTick);
                }

                ImGui::Separator();

                if (ImGui::BeginMenu(i18n.Label("menu.language", "MenuLanguage").c_str()))
                {
                    const bool isSystem = state.preferredLanguage.empty();
                    const bool isEn = (state.preferredLanguage == kLocaleEnglish);
                    const bool isKo = (state.preferredLanguage == kLocaleKorean);

                    if (ImGui::MenuItem(i18n.Label("menu.language_system", "LangSystem").c_str(), nullptr, isSystem))
                    {
                        App::ApplyLanguagePreference(state, "", true);
                    }
                    if (ImGui::MenuItem(i18n.Label("menu.language_en_us", "LangEnUs").c_str(), nullptr, isEn))
                    {
                        App::ApplyLanguagePreference(state, kLocaleEnglish, true);
                    }
                    if (ImGui::MenuItem(i18n.Label("menu.language_ko_kr", "LangKoKr").c_str(), nullptr, isKo))
                    {
                        App::ApplyLanguagePreference(state, kLocaleKorean, true);
                    }
                    ImGui::EndMenu();
                }

                ImGui::EndMenu();
            }

            if (ImGui::MenuItem(i18n.Label("menu.reset_module_order", "ResetOrder").c_str()))
            {
                App::ResetModuleOrder(state);
            }

            ImGui::Separator();

            if (ImGui::MenuItem(i18n.Label("menu.close_powertoys", "ClosePowerToys").c_str()))
            {
                App::ClosePowerToysAndSettings(state);
            }
        }

        void AboutMenuItems(AppState& state)
        {
            const auto& i18n = state.i18n;

            if (ImGui::MenuItem(i18n.Label("menu.update", "MenuUpdate").c_str()))
            {
                state.requestOpenUpdate = true;
                state.RequestFrames();
            }
            ImGui::Separator();
            if (ImGui::MenuItem(i18n.Label("menu.about_app", "MenuAboutApp").c_str()))
            {
                state.requestOpenAbout = true;
                state.RequestFrames();
            }
        }

        // A header button that opens a menu under itself. Returns its width.
        float HeaderMenu(AppState& state, const char* id, const char* title, float x, float height, void (*items)(AppState&))
        {
            const auto& p = Theme::GetOverseerPalette();
            const float scale = state.GetDpiScale();
            ImDrawList* dl = ImGui::GetWindowDrawList();

            ImGui::PushID(id);
            ImGui::PushFont(state.fonts.Display(), AppFonts::kDisplayBaseSize);
            const float width = std::floor(ImGui::CalcTextSize(title).x + 36.0f * scale);
            ImGui::SetCursorPos(ImVec2(x, 0.0f));
            const bool clicked = ImGui::InvisibleButton("##menu", ImVec2(width, height), ImGuiButtonFlags_EnableNav);
            const bool lit = ImGui::IsItemHovered() || (ImGui::IsItemFocused() && ImGui::GetIO().NavVisible);
            const bool open = ImGui::IsPopupOpen("##items");
            if (open)
            {
                dl->AddRectFilled(ImVec2(x, 0.0f), ImVec2(x + width, height), Theme::ToU32(p.bgPanel));
                dl->AddRectFilled(ImVec2(x, height - 3.0f * scale), ImVec2(x + width, height), Theme::ToU32(p.fgPrimary));
            }
            dl->AddText(
                ImVec2(x + 18.0f * scale, std::floor((height - ImGui::GetFontSize()) * 0.5f)),
                Theme::ToU32(open ? p.fgPrimary : lit ? p.fgHot : p.fgMid),
                title);
            ImGui::PopFont();

            if (clicked)
            {
                ImGui::OpenPopup("##items");
                App::PlayUiSound(state, SoundId::UiMenuOpen);
                state.RequestFrames();
            }
            ImGui::SetNextWindowPos(ImVec2(x, height));
            if (ImGui::BeginPopup("##items"))
            {
                items(state);
                ImGui::EndPopup();
            }
            ImGui::PopID();
            return width;
        }
    }

    void RenderHeader(AppState& state, const ImVec2& size)
    {
        const auto& p = Theme::GetOverseerPalette();
        const float scale = state.GetDpiScale();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImU32 line = Theme::ToU32(p.lineDim);

        float x = HeaderMenu(state, "Main", state.Tr("menu.main"), 0.0f, size.y, MainMenuItems);
        HeaderMenu(state, "About", state.Tr("menu.about"), x, size.y, AboutMenuItems);
        dl->AddLine(ImVec2(0.0f, size.y), ImVec2(size.x, size.y), line, std::max(1.0f, std::floor(scale)));

        // Conflicts, at the right edge. Shown only when there are any.
        float right = size.x;
        if (state.internalConflictCount > 0 || state.ledgerConflictsOnly)
        {
            const std::string count = std::to_string(state.internalConflictCount);
            const std::string label = state.i18n.Format("ledger.conflicts_pill", { count });
            const float icon = std::floor(14.0f * scale);
            const float width = std::floor(ImGui::CalcTextSize(label.c_str()).x + icon + 34.0f * scale);
            right -= width;
            ImGui::SetCursorPos(ImVec2(right, 0.0f));
            if (ImGui::InvisibleButton("##conflicts", ImVec2(width, size.y), ImGuiButtonFlags_EnableNav))
            {
                state.ledgerConflictsOnly = !state.ledgerConflictsOnly;
                state.RequestFrames();
            }
            const bool on = state.ledgerConflictsOnly;
            const bool lit = ImGui::IsItemHovered() || (ImGui::IsItemFocused() && ImGui::GetIO().NavVisible);
            if (on || lit)
            {
                dl->AddRectFilled(ImVec2(right, 0.0f), size, Theme::ToU32(p.stateError, on ? 1.0f : 0.18f));
            }
            dl->AddLine(ImVec2(right, 0.0f), ImVec2(right, size.y), line, 1.0f * scale);
            const ImU32 color = Theme::ToU32(on ? p.bgVoid : p.stateError);
            const ImVec2 iconMin(right + 14.0f * scale, std::floor((size.y - icon) * 0.5f));
            state.iconAtlas.DrawIcon(dl, UiIcon::Warning, iconMin, ImVec2(iconMin.x + icon, iconMin.y + icon), color);
            dl->AddText(ImVec2(iconMin.x + icon + 6.0f * scale, std::floor((size.y - ImGui::GetFontSize()) * 0.5f)), color, label.c_str());
        }

        // Search starts where the shortcuts start.
        x = std::floor((Panel::kRailWidth + Panel::kBodyPaddingX) * scale) - ImGui::GetStyle().FramePadding.x;
        if (!state.hotkeyCapture.IsActive() && ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_F, ImGuiInputFlags_RouteGlobal))
        {
            state.requestFocusFilter = true;
        }
        if (std::exchange(state.requestFocusFilter, false))
        {
            ImGui::SetKeyboardFocusHere();
            state.RequestFrames();
        }
        ImGui::SetCursorPos(ImVec2(x, std::floor((size.y - ImGui::GetFrameHeight()) * 0.5f)));
        ImGui::SetNextItemWidth(std::min(Panel::kSearchWidth * scale, right - x - 24.0f * scale));
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4());
        ImGui::PushStyleColor(ImGuiCol_TextDisabled, p.fgMid);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
        if (ImGui::InputTextWithHint(
                "##search",
                state.Tr("ledger.filter_hint"),
                state.ledgerFilterBuf.data(),
                state.ledgerFilterBuf.size(),
                ImGuiInputTextFlags_EscapeClearsAll))
        {
            state.RequestFrames();
        }
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(2);
    }

    void RenderFooter(AppState& state, const ImVec2& pos, const ImVec2& size)
    {
        const auto& p = Theme::GetOverseerPalette();
        const float scale = state.GetDpiScale();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddLine(pos, ImVec2(pos.x + size.x, pos.y), Theme::ToU32(p.lineDim), std::max(1.0f, std::floor(scale)));

        const bool capturing = state.hotkeyCapture.IsActive();
        dl->AddText(
            ImVec2(pos.x + 16.0f * scale, std::floor(pos.y + (size.y - ImGui::GetFontSize()) * 0.5f)),
            Theme::ToU32(capturing ? p.fgPrimary : p.fgMid),
            state.Tr(capturing ? "footer.capture_hint" : "footer.hint"));

        const std::string label = state.i18n.Label("footer.reset_keymap", "ResetKeymap");
        const float width = std::floor(ImGui::CalcTextSize(label.c_str(), nullptr, true).x + 24.0f * scale);
        const float height = std::floor(25.0f * scale);
        ImGui::SetCursorPos(ImVec2(pos.x + size.x - width - 12.0f * scale, std::floor(pos.y + (size.y - height) * 0.5f)));
        if (ImGui::Button(label.c_str(), ImVec2(width, height)))
        {
            state.hotkeyCapture.Cancel();
            state.requestOpenResetKeymap = true;
            App::PlayUiSound(state, SoundId::UiMenuOpen);
            state.RequestFrames();
        }
    }
}
