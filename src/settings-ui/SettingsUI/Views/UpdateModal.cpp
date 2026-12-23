#include "pch.h"

#include "Views/Views.h"
#include "App.h"
#include "JsonDoc.h"
#include "Theme.h"
#include "Views/Widgets.h"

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
        const auto& p = Theme::GetOverseerPalette();
        const float scale = state.GetDpiScale();
        const auto& i18n = state.i18n;
        const std::string modalId = i18n.Label("update.modal_title", "SoftwareUpdateModal");

        if (state.requestOpenUpdate)
        {
            ImGui::OpenPopup(modalId.c_str());
            state.requestOpenUpdate = false;
            state.updateSwapperTriggered = false;
            if (!state.updater.IsBusy())
            {
                state.updater.StartCheck(state.hwnd, state.productVersionUtf8);
            }
            state.RequestFrames();
        }

        const bool open = Widgets::BeginDialog(modalId.c_str(), scale);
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

        const float labelWidth = 120.0f * scale;
        Widgets::DetailRow(i18n.Get("update.installed"), state.productVersionUtf8 + " (" + Updater::GetHardwareArchTag() + ")", labelWidth);
        if (!snap.release.tagName.empty())
        {
            Widgets::DetailRow(i18n.Get("update.latest"), snap.release.tagName, labelWidth);
        }
        ImGui::Separator();

        switch (snap.phase)
        {
        case UpdatePhase::Idle:
        case UpdatePhase::Checking:
            ImGui::TextWrapped("%s", i18n.Get("update.status_checking"));
            break;

        case UpdatePhase::UpToDate:
            ImGui::TextWrapped("%s", i18n.Get("update.status_up_to_date"));
            break;

        case UpdatePhase::UpdateAvailable:
        {
            const std::string sizeStr = FormatBytes(snap.release.zipSizeBytes);
            ImGui::TextWrapped("%s", i18n.Format("update.status_available", { snap.release.releaseName, sizeStr }).c_str());
            break;
        }

        case UpdatePhase::Downloading:
        {
            const std::string gotStr = FormatBytes(snap.bytesDownloaded);
            if (snap.totalBytes > 0)
            {
                const std::string totStr = FormatBytes(snap.totalBytes);
                ImGui::TextWrapped("%s", i18n.Format("update.status_downloading_total", { snap.release.zipAssetName, gotStr, totStr }).c_str());
            }
            else
            {
                ImGui::TextWrapped("%s", i18n.Format("update.status_downloading", { snap.release.zipAssetName, gotStr }).c_str());
            }

            const float fraction = (snap.totalBytes > 0)
                ? std::clamp(static_cast<float>(snap.bytesDownloaded) / static_cast<float>(snap.totalBytes), 0.0f, 1.0f)
                : 0.0f;
            ImGui::ProgressBar(fraction, ImVec2(-1.0f, 6.0f * scale), "");
            break;
        }

        case UpdatePhase::Verifying:
            ImGui::TextWrapped("%s", i18n.Get("update.status_verifying"));
            break;

        case UpdatePhase::LaunchingSwapper:
            ImGui::TextWrapped("%s", i18n.Get("update.status_launching"));
            break;

        case UpdatePhase::Error:
            ImGui::PushStyleColor(ImGuiCol_Text, p.stateError);
            ImGui::TextWrapped("%s", i18n.Format("update.status_error", { snap.errorMessage }).c_str());
            ImGui::PopStyleColor();
            break;
        }

        // Release notes box when available.
        if (!snap.release.body.empty() &&
            (snap.phase == UpdatePhase::UpdateAvailable || snap.phase == UpdatePhase::UpToDate))
        {
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Text, p.fgMid);
            ImGui::TextUnformatted(i18n.Get("update.release_notes"));
            ImGui::PopStyleColor();

            ImGui::PushStyleColor(ImGuiCol_ChildBg, p.bgVoid);
            if (ImGui::BeginChild("##UpdateReleaseNotes", ImVec2(0.0f, 150.0f * scale), ImGuiChildFlags_Borders))
            {
                ImGui::TextWrapped("%s", Updater::PlainReleaseNotes(snap.release.body).c_str());
            }
            ImGui::EndChild();
            ImGui::PopStyleColor();
        }

        ImGui::Spacing();

        // Extra actions at the left. Close and the main action at the right.
        const bool busy = state.updater.IsBusy();
        const std::string check = i18n.Label("update.btn_check_again", "UpdateCheckBtn");
        ImGui::BeginDisabled(busy);
        if (ImGui::Button(check.c_str(), ImVec2(Widgets::DialogButtonWidth(check.c_str(), scale), 0.0f)))
        {
            state.updater.StartCheck(state.hwnd, state.productVersionUtf8);
            state.RequestFrames();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();

        if (!snap.release.htmlUrl.empty())
        {
            ImGui::AlignTextToFramePadding();
            if (ImGui::TextLink(i18n.Label("update.btn_github", "UpdateGitHubBtn").c_str()))
            {
                const std::wstring wideUrl = Utf8ToWide(snap.release.htmlUrl);
                ShellExecuteW(state.hwnd, L"open", wideUrl.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            }
            ImGui::SameLine();
        }

        const bool available = snap.phase == UpdatePhase::UpdateAvailable;
        const bool canInstall = available || snap.phase == UpdatePhase::UpToDate;
        const std::string close = i18n.Label(busy ? "update.btn_cancel" : "update.btn_close", "UpdateCloseBtn");
        const std::string install = i18n.Label(available ? "update.btn_download_install" : "update.btn_reinstall", "UpdateInstallBtn");
        const float closeWidth = Widgets::DialogButtonWidth(close.c_str(), scale);
        const float installWidth = Widgets::DialogButtonWidth(install.c_str(), scale);
        Widgets::AlignRight(closeWidth + (canInstall ? installWidth + ImGui::GetStyle().ItemSpacing.x : 0.0f));

        const bool canClose = (snap.phase != UpdatePhase::LaunchingSwapper);
        ImGui::BeginDisabled(!canClose);
        const bool closeClicked = ImGui::Button(close.c_str(), ImVec2(closeWidth, 0.0f));
        ImGui::SetItemDefaultFocus();
        ImGui::EndDisabled();

        if (canInstall)
        {
            ImGui::SameLine();
            ImGui::BeginDisabled(busy);
            // Reinstalling the same version is not what this dialog is about, so it is not yellow.
            if (available ? Widgets::PrimaryButton(install.c_str(), ImVec2(installWidth, 0.0f)) : ImGui::Button(install.c_str(), ImVec2(installWidth, 0.0f)))
            {
                App::PlayUiSound(state, PowerToys::Sound::SoundId::UiMenuOpen);
                state.updater.StartDownloadAndInstall(state.hwnd, state.exeDirectory);
                state.RequestFrames();
            }
            ImGui::EndDisabled();
        }

        if (closeClicked || (canClose && ImGui::IsKeyPressed(ImGuiKey_Escape, false)))
        {
            if (busy)
            {
                state.updater.CancelAndJoin();
            }
            ImGui::CloseCurrentPopup();
            state.updateOpen = false;
            state.RequestFrames();
        }

        ImGui::EndPopup();
    }
}
