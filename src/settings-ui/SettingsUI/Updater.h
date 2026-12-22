#pragma once

#include "UpdaterModel.h"

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

namespace SettingsGui::Updater
{
    inline constexpr UINT WM_APP_UPDATER_STATE_CHANGED = WM_APP + 105;

    // Detects the host machine's native hardware architecture ("ARM64" or "x64").
    std::string GetHardwareArchTag();

    enum class UpdatePhase
    {
        Idle,
        Checking,
        UpToDate,
        UpdateAvailable,
        Downloading,
        Verifying,
        LaunchingSwapper,
        Error
    };

    struct UpdateSnapshot
    {
        UpdatePhase phase = UpdatePhase::Idle;
        std::string currentVersion;
        GitHubReleaseInfo release;
        int64_t bytesDownloaded = 0;
        int64_t totalBytes = 0;
        std::string statusMessage;
        std::string errorMessage;
        bool verifiedSha256 = false;
    };

    class UpdaterController
    {
    public:
        UpdaterController() = default;
        ~UpdaterController();

        UpdaterController(const UpdaterController&) = delete;
        UpdaterController& operator=(const UpdaterController&) = delete;

        void StartCheck(HWND notifyHwnd, std::string currentVersionUtf8);
        void StartDownloadAndInstall(HWND notifyHwnd, std::wstring installDir);
        void CancelAndJoin();

        UpdateSnapshot GetSnapshot() const;
        bool IsBusy() const noexcept;

    private:
        void JoinWorkerIfFinished();
        void JoinWorker();
        void NotifyUi(HWND hwnd) noexcept;

        mutable std::mutex m_mutex;
        UpdateSnapshot m_snapshot{};
        std::atomic<bool> m_cancelRequested{ false };
        std::atomic<bool> m_workerRunning{ false };
        std::thread m_worker;
    };
}
