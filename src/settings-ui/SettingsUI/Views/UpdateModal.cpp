#include "pch.h"

#include "Views/Views.h"
#include "App.h"
#include "JsonDoc.h"
#include "Theme.h"

#include <cstdio>

namespace SettingsGui::Views
{
    namespace
    {
        std::string FormatBytes(int64_t bytes)
        {
            char buf[64]{};
            if (bytes >= 1024LL * 1024LL)
            {
                std::snprintf(buf, sizeof(buf), "%.2f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
            }
            else if (bytes >= 1024LL)
            {
                std::snprintf(buf, sizeof(buf), "%.1f KB", static_cast<double>(bytes) / 1024.0);
            }
            else
            {
                std::snprintf(buf, sizeof(buf), "%lld B", static_cast<long long>(bytes));
            }
            return buf;
        }
    }

    void RenderUpdateModal(AppState& state)
    {
        using Updater::UpdatePhase;
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        const auto& p = Theme::GetOverseerPalette();
        const float scale = state.GetDpiScale();

        if (state.requestOpenUpdate)
        {
            ImGui::OpenPopup("Software Update");
            state.requestOpenUpdate = false;
            state.updateSwapperTriggered = false;
            if (!state.updater.IsBusy())
            {
                state.updater.StartCheck(state.hwnd, state.productVersionUtf8);
            }
            state.RequestFrames();
        }

        const ImVec2 center = viewport->GetCenter();
        ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(540.0f * scale, 0.0f), ImGuiCond_Appearing);

        constexpr ImGuiWindowFlags kModalFlags =
            ImGuiWindowFlags_AlwaysAutoResize |
            ImGuiWindowFlags_NoSavedSettings |
            ImGuiWindowFlags_NoCollapse;

        const bool open = ImGui::BeginPopupModal("Software Update", nullptr, kModalFlags);
        state.updateOpen = open;
        if (!open)
        {
            return;
        }

        const Updater::UpdateSnapshot snap = state.updater.GetSnapshot();

        // If the swapper has been launched, close PowerToys + Settings UI cleanly once.
        if (snap.phase == UpdatePhase::LaunchingSwapper && !state.updateSwapperTriggered)
        {
            state.updateSwapperTriggered = true;
            App::ClosePowerToysAndSettings(state);
        }

        // Keep redrawing smoothly while checking or downloading.
        if (snap.phase == UpdatePhase::Checking ||
            snap.phase == UpdatePhase::Downloading ||
            snap.phase == UpdatePhase::Verifying)
        {
            state.RequestFrames(2);
        }

        ImGui::PushFont(state.fonts.Display());
        ImGui::PushStyleColor(ImGuiCol_Text, p.fgPrimary);
        ImGui::TextUnformatted("FIRMWARE UPDATE CHANNEL");
        ImGui::PopStyleColor();
        ImGui::PopFont();

        ImGui::PushStyleColor(ImGuiCol_Text, p.fgMid);
        ImGui::Text("GITHUB RELEASES — %.*s/%.*s",
            static_cast<int>(Updater::kDefaultRepoOwner.size()), Updater::kDefaultRepoOwner.data(),
            static_cast<int>(Updater::kDefaultRepoName.size()), Updater::kDefaultRepoName.data());
        ImGui::PopStyleColor();

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        ImGui::PushStyleColor(ImGuiCol_Text, p.fgHot);
        ImGui::Text("INSTALLED: %s (%s)", state.productVersionUtf8.c_str(), Updater::GetHardwareArchTag().c_str());
        if (!snap.release.tagName.empty())
        {
            ImGui::Text("LATEST:    %s", snap.release.tagName.c_str());
        }
        else
        {
            ImGui::TextUnformatted("LATEST:    --");
        }
        ImGui::PopStyleColor();

        ImGui::Spacing();

        switch (snap.phase)
        {
        case UpdatePhase::Idle:
        case UpdatePhase::Checking:
            ImGui::PushStyleColor(ImGuiCol_Text, p.fgPrimary);
            ImGui::TextWrapped("Checking GitHub Releases for a newer build...");
            ImGui::PopStyleColor();
            break;

        case UpdatePhase::UpToDate:
            ImGui::PushStyleColor(ImGuiCol_Text, p.fgPrimary);
            ImGui::TextWrapped("STATUS: UP TO DATE — You are running the latest release.");
            ImGui::PopStyleColor();
            break;

        case UpdatePhase::UpdateAvailable:
            ImGui::PushStyleColor(ImGuiCol_Text, p.fgPrimary);
            ImGui::TextWrapped("UPDATE READY: %s (%s)",
                snap.release.releaseName.c_str(),
                FormatBytes(snap.release.zipSizeBytes).c_str());
            ImGui::PopStyleColor();
            break;

        case UpdatePhase::Downloading:
        {
            ImGui::PushStyleColor(ImGuiCol_Text, p.fgPrimary);
            if (snap.totalBytes > 0)
            {
                ImGui::Text("Downloading %s (%s / %s)...",
                    snap.release.zipAssetName.c_str(),
                    FormatBytes(snap.bytesDownloaded).c_str(),
                    FormatBytes(snap.totalBytes).c_str());
            }
            else
            {
                ImGui::Text("Downloading %s (%s)...",
                    snap.release.zipAssetName.c_str(),
                    FormatBytes(snap.bytesDownloaded).c_str());
            }
            ImGui::PopStyleColor();

            const float fraction = (snap.totalBytes > 0)
                ? std::clamp(static_cast<float>(snap.bytesDownloaded) / static_cast<float>(snap.totalBytes), 0.0f, 1.0f)
                : 0.0f;
            ImGui::PushStyleColor(ImGuiCol_PlotHistogram, p.fgPrimary);
            ImGui::ProgressBar(fraction, ImVec2(-1.0f, 20.0f * scale));
            ImGui::PopStyleColor();
            break;
        }

        case UpdatePhase::Verifying:
            ImGui::PushStyleColor(ImGuiCol_Text, p.fgPrimary);
            ImGui::TextWrapped("Verifying SHA-256 package integrity...");
            ImGui::PopStyleColor();
            break;

        case UpdatePhase::LaunchingSwapper:
            ImGui::PushStyleColor(ImGuiCol_Text, p.fgPrimary);
            ImGui::TextWrapped("Package verified. Closing PowerToys to apply update and relaunch...");
            ImGui::PopStyleColor();
            break;

        case UpdatePhase::Error:
            ImGui::PushStyleColor(ImGuiCol_Text, p.stateError);
            ImGui::TextWrapped("ERROR: %s", snap.errorMessage.c_str());
            ImGui::PopStyleColor();
            break;
        }

        // Release notes box when available.
        if (!snap.release.body.empty() &&
            (snap.phase == UpdatePhase::UpdateAvailable || snap.phase == UpdatePhase::UpToDate))
        {
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Text, p.fgMid);
            ImGui::TextUnformatted("RELEASE NOTES:");
            ImGui::PopStyleColor();

            ImGui::PushStyleColor(ImGuiCol_ChildBg, p.bgPanel);
            if (ImGui::BeginChild("##UpdateReleaseNotes", ImVec2(500.0f * scale, 150.0f * scale), ImGuiChildFlags_Borders))
            {
                ImGui::PushStyleColor(ImGuiCol_Text, p.fgHot);
                ImGui::TextWrapped("%s", snap.release.body.c_str());
                ImGui::PopStyleColor();
            }
            ImGui::EndChild();
            ImGui::PopStyleColor();
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        const bool busy = state.updater.IsBusy();
        const float btnH = 0.0f;

        if (snap.phase == UpdatePhase::UpdateAvailable || snap.phase == UpdatePhase::UpToDate)
        {
            const char* installLabel = (snap.phase == UpdatePhase::UpdateAvailable)
                ? "[ DOWNLOAD & INSTALL ]"
                : "[ REINSTALL LATEST ]";

            ImGui::BeginDisabled(busy);
            ImGui::PushStyleColor(ImGuiCol_Button, p.fgPrimary);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, p.fgHot);
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, p.fgPrimary);
            ImGui::PushStyleColor(ImGuiCol_Text, p.bgVoid);
            if (ImGui::Button(installLabel, ImVec2(0.0f, btnH)))
            {
                App::PlayUiSound(state, PowerToys::Sound::SoundId::UiMenuOpen);
                state.updater.StartDownloadAndInstall(state.hwnd, state.exeDirectory);
                state.RequestFrames();
            }
            ImGui::PopStyleColor(4);
            ImGui::EndDisabled();
            ImGui::SameLine();
        }

        if (!snap.release.htmlUrl.empty())
        {
            if (ImGui::Button("[ GITHUB ]", ImVec2(0.0f, btnH)))
            {
                const std::wstring wideUrl = Utf8ToWide(snap.release.htmlUrl);
                ShellExecuteW(state.hwnd, L"open", wideUrl.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            }
            ImGui::SameLine();
        }

        ImGui::BeginDisabled(busy);
        if (ImGui::Button("[ CHECK AGAIN ]", ImVec2(0.0f, btnH)))
        {
            state.updater.StartCheck(state.hwnd, state.productVersionUtf8);
            state.RequestFrames();
        }
        ImGui::EndDisabled();

        ImGui::SameLine();

        const bool canClose = (snap.phase != UpdatePhase::LaunchingSwapper);
        ImGui::BeginDisabled(!canClose);
        if (ImGui::Button("[ CLOSE ]", ImVec2(0.0f, btnH)) ||
            (canClose && ImGui::IsKeyPressed(ImGuiKey_Escape)))
        {
            if (busy)
            {
                state.updater.CancelAndJoin();
            }
            ImGui::CloseCurrentPopup();
            state.updateOpen = false;
            state.RequestFrames();
        }
        ImGui::EndDisabled();

        ImGui::EndPopup();
    }
}
