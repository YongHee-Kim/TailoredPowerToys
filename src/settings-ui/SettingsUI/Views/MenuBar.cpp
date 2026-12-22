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

        ImGui::PushStyleColor(ImGuiCol_MenuBarBg, p.bgVoid);
        ImGui::PushStyleColor(ImGuiCol_Text, p.fgHot);

        if (ImGui::BeginMenuBar())
        {
            if (ImGui::BeginMenu("Main"))
            {
                if (ImGui::IsWindowAppearing())
                {
                    App::PlayUiSound(state, SoundId::UiMenuOpen);
                }

                if (ImGui::MenuItem("Open settings.json"))
                {
                    App::OpenSettingsJsonInEditor(state);
                    state.RequestFrames();
                }

                if (ImGui::MenuItem("Open settings folder"))
                {
                    App::OpenSettingsFolder(state);
                    state.RequestFrames();
                }

                if (ImGui::BeginMenu("Appearance"))
                {
                    if (ImGui::MenuItem("Boot splash", nullptr, &state.uiState.bootSplash))
                    {
                        App::ScheduleUiStateSave(state);
                        state.RequestFrames();
                    }

                    ImGui::Separator();

                    if (ImGui::MenuItem("Sound effects", nullptr, &state.uiState.sound))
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
                    if (ImGui::SliderInt("Volume", &volume, 0, 100, "%d%%"))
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

                    ImGui::EndMenu();
                }

                if (ImGui::MenuItem("Reset grid layout"))
                {
                    App::ResetGridLayout(state);
                }

                ImGui::Separator();

                if (ImGui::MenuItem("Close PowerToys"))
                {
                    App::ClosePowerToysAndSettings(state);
                }

                ImGui::EndMenu();
            }

            if (ImGui::BeginMenu("About"))
            {
                if (ImGui::IsWindowAppearing())
                {
                    App::PlayUiSound(state, SoundId::UiMenuOpen);
                }
                if (ImGui::MenuItem("Update"))
                {
                    state.requestOpenUpdate = true;
                    state.RequestFrames();
                }
                ImGui::Separator();
                if (ImGui::MenuItem("About Tailored PowerToys"))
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
