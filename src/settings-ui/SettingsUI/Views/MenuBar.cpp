#include "pch.h"

#include "Views/Views.h"
#include "App.h"
#include "Theme.h"

namespace SettingsGui::Views
{
    void RenderMenuBar(AppState& state)
    {
        using PowerToys::Sound::SoundId;
        const auto& p = Theme::GetOverseerPalette();
        const float scale = state.GetDpiScale();
        const auto& i18n = state.i18n;

        ImGui::PushStyleColor(ImGuiCol_MenuBarBg, p.bgVoid);
        ImGui::PushStyleColor(ImGuiCol_Text, p.fgHot);

        if (ImGui::BeginMenuBar())
        {
            if (ImGui::BeginMenu(i18n.Label("menu.main", "MenuMain").c_str()))
            {
                if (ImGui::IsWindowAppearing())
                {
                    App::PlayUiSound(state, SoundId::UiMenuOpen);
                }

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

                    ImGui::SetNextItemWidth(160.0f * scale);
                    int volume = state.uiState.volume;
                    if (ImGui::SliderInt(i18n.Label("menu.volume", "VolumeSlider").c_str(), &volume, 0, 100, "%d%%"))
                    {
                        state.uiState.volume = std::clamp(volume, 0, 100);
                        state.soundPlayer.SetVolume(static_cast<float>(state.uiState.volume) / 100.0f);
                        App::ScheduleUiStateSave(state);
                        state.RequestFrames();
                    }
                    if (ImGui::IsItemDeactivatedAfterEdit() && state.uiState.sound)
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

                if (ImGui::MenuItem(i18n.Label("menu.reset_grid_layout", "ResetGrid").c_str()))
                {
                    App::ResetGridLayout(state);
                }

                ImGui::Separator();

                if (ImGui::MenuItem(i18n.Label("menu.close_powertoys", "ClosePowerToys").c_str()))
                {
                    App::ClosePowerToysAndSettings(state);
                }

                ImGui::EndMenu();
            }

            if (ImGui::BeginMenu(i18n.Label("menu.about", "MenuAbout").c_str()))
            {
                if (ImGui::IsWindowAppearing())
                {
                    App::PlayUiSound(state, SoundId::UiMenuOpen);
                }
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
                ImGui::EndMenu();
            }

            ImGui::EndMenuBar();
        }

        ImGui::PopStyleColor(2);
    }
}
