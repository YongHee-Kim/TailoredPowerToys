#include "pch.h"

#include "Updater.h"
#include "JsonDoc.h"

#include <bcrypt.h>
#include <winhttp.h>

#include <common/logger/logger.h>
#include <common/version/version.h>

#include <fstream>
#include <iomanip>
#include <sstream>

namespace SettingsGui::Updater
{
    namespace
    {
        struct WinHttpHandleCloser
        {
            void operator()(HINTERNET h) const noexcept
            {
                if (h != nullptr)
                {
                    WinHttpCloseHandle(h);
                }
            }
        };
        using UniqueWinHttpHandle = std::unique_ptr<void, WinHttpHandleCloser>;

        std::string GetCurrentArchTag()
        {
            return GetHardwareArchTag();
        }

        struct ParsedUrl
        {
            std::wstring host;
            std::wstring pathAndQuery;
            INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
            bool isHttps = true;
        };

        bool CrackHttpsUrl(std::string_view urlUtf8, ParsedUrl& outParsed)
        {
            const std::wstring wideUrl = Utf8ToWide(urlUtf8);
            URL_COMPONENTS uc{};
            uc.dwStructSize = sizeof(uc);
            uc.dwHostNameLength = static_cast<DWORD>(-1);
            uc.dwUrlPathLength = static_cast<DWORD>(-1);
            uc.dwExtraInfoLength = static_cast<DWORD>(-1);

            if (!WinHttpCrackUrl(wideUrl.c_str(), static_cast<DWORD>(wideUrl.size()), 0, &uc))
            {
                return false;
            }
            if (uc.nScheme != INTERNET_SCHEME_HTTPS && uc.nScheme != INTERNET_SCHEME_HTTP)
            {
                return false;
            }

            outParsed.host.assign(uc.lpszHostName, uc.dwHostNameLength);
            outParsed.pathAndQuery.assign(uc.lpszUrlPath, uc.dwUrlPathLength);
            if (uc.dwExtraInfoLength > 0 && uc.lpszExtraInfo != nullptr)
            {
                outParsed.pathAndQuery.append(uc.lpszExtraInfo, uc.dwExtraInfoLength);
            }
            if (outParsed.pathAndQuery.empty())
            {
                outParsed.pathAndQuery = L"/";
            }
            outParsed.port = uc.nPort;
            outParsed.isHttps = (uc.nScheme == INTERNET_SCHEME_HTTPS);
            return !outParsed.host.empty();
        }

        bool HttpGetToString(
            std::string_view urlUtf8,
            std::wstring_view userAgent,
            const std::atomic<bool>& cancelFlag,
            std::string& outBody,
            DWORD& outStatusCode,
            std::string& outError)
        {
            outBody.clear();
            outStatusCode = 0;
            outError.clear();

            ParsedUrl parsed{};
            if (!CrackHttpsUrl(urlUtf8, parsed))
            {
                outError = "Invalid update URL.";
                return false;
            }

            UniqueWinHttpHandle session(WinHttpOpen(
                std::wstring(userAgent).c_str(),
                WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                WINHTTP_NO_PROXY_NAME,
                WINHTTP_NO_PROXY_BYPASS,
                0));
            if (!session)
            {
                outError = "WinHTTP initialization failed.";
                return false;
            }

            WinHttpSetTimeouts(session.get(), 10000, 10000, 15000, 30000);

            UniqueWinHttpHandle connect(WinHttpConnect(session.get(), parsed.host.c_str(), parsed.port, 0));
            if (!connect)
            {
                outError = "Failed to connect to GitHub.";
                return false;
            }

            const DWORD flags = parsed.isHttps ? WINHTTP_FLAG_SECURE : 0;
            UniqueWinHttpHandle request(WinHttpOpenRequest(
                connect.get(),
                L"GET",
                parsed.pathAndQuery.c_str(),
                nullptr,
                WINHTTP_NO_REFERER,
                WINHTTP_DEFAULT_ACCEPT_TYPES,
                flags));
            if (!request)
            {
                outError = "Failed to create HTTP request.";
                return false;
            }

            DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
            WinHttpSetOption(request.get(), WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

            const wchar_t* headers = L"Accept: application/vnd.github+json\r\nX-GitHub-Api-Version: 2022-11-28\r\n";
            if (!WinHttpSendRequest(request.get(), headers, static_cast<DWORD>(-1), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
                !WinHttpReceiveResponse(request.get(), nullptr))
            {
                outError = "Network request failed (error " + std::to_string(GetLastError()) + ").";
                return false;
            }

            DWORD statusSize = sizeof(outStatusCode);
            WinHttpQueryHeaders(
                request.get(),
                WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                WINHTTP_HEADER_NAME_BY_INDEX,
                &outStatusCode,
                &statusSize,
                WINHTTP_NO_HEADER_INDEX);

            constexpr size_t kMaxResponseBytes = 4U * 1024U * 1024U;
            std::vector<char> chunk(16384);
            for (;;)
            {
                if (cancelFlag.load())
                {
                    outError = "Canceled.";
                    return false;
                }

                DWORD avail = 0;
                if (!WinHttpQueryDataAvailable(request.get(), &avail))
                {
                    outError = "Failed reading HTTP response.";
                    return false;
                }
                if (avail == 0)
                {
                    break;
                }

                const DWORD toRead = static_cast<DWORD>(std::min<size_t>(avail, chunk.size()));
                DWORD bytesRead = 0;
                if (!WinHttpReadData(request.get(), chunk.data(), toRead, &bytesRead))
                {
                    outError = "Failed reading HTTP data.";
                    return false;
                }
                if (bytesRead == 0)
                {
                    break;
                }
                if (outBody.size() + bytesRead > kMaxResponseBytes)
                {
                    outError = "HTTP response exceeded safety limit.";
                    return false;
                }
                outBody.append(chunk.data(), bytesRead);
            }

            if (outStatusCode == 404)
            {
                outError = "No published GitHub Releases found yet.";
                return false;
            }
            if (outStatusCode < 200 || outStatusCode >= 300)
            {
                outError = "GitHub returned HTTP " + std::to_string(outStatusCode) + ".";
                return false;
            }

            return true;
        }

        bool HttpDownloadToFile(
            std::string_view urlUtf8,
            std::wstring_view userAgent,
            const std::filesystem::path& destPath,
            const std::atomic<bool>& cancelFlag,
            const std::function<void(int64_t downloaded, int64_t total)>& onProgress,
            std::string& outError)
        {
            outError.clear();

            ParsedUrl parsed{};
            if (!CrackHttpsUrl(urlUtf8, parsed))
            {
                outError = "Invalid download URL.";
                return false;
            }

            UniqueWinHttpHandle session(WinHttpOpen(
                std::wstring(userAgent).c_str(),
                WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                WINHTTP_NO_PROXY_NAME,
                WINHTTP_NO_PROXY_BYPASS,
                0));
            if (!session)
            {
                outError = "WinHTTP initialization failed.";
                return false;
            }

            WinHttpSetTimeouts(session.get(), 10000, 15000, 15000, 60000);

            UniqueWinHttpHandle connect(WinHttpConnect(session.get(), parsed.host.c_str(), parsed.port, 0));
            if (!connect)
            {
                outError = "Failed to connect to download host.";
                return false;
            }

            const DWORD flags = parsed.isHttps ? WINHTTP_FLAG_SECURE : 0;
            UniqueWinHttpHandle request(WinHttpOpenRequest(
                connect.get(),
                L"GET",
                parsed.pathAndQuery.c_str(),
                nullptr,
                WINHTTP_NO_REFERER,
                WINHTTP_DEFAULT_ACCEPT_TYPES,
                flags));
            if (!request)
            {
                outError = "Failed to open download request.";
                return false;
            }

            DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
            WinHttpSetOption(request.get(), WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

            if (!WinHttpSendRequest(request.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
                !WinHttpReceiveResponse(request.get(), nullptr))
            {
                outError = "Download request failed (error " + std::to_string(GetLastError()) + ").";
                return false;
            }

            DWORD statusCode = 0;
            DWORD statusSize = sizeof(statusCode);
            WinHttpQueryHeaders(
                request.get(),
                WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                WINHTTP_HEADER_NAME_BY_INDEX,
                &statusCode,
                &statusSize,
                WINHTTP_NO_HEADER_INDEX);
            if (statusCode < 200 || statusCode >= 300)
            {
                outError = "Download failed with HTTP " + std::to_string(statusCode) + ".";
                return false;
            }

            int64_t contentLength = 0;
            wchar_t lenBuf[64]{};
            DWORD lenBufSize = sizeof(lenBuf);
            if (WinHttpQueryHeaders(
                    request.get(),
                    WINHTTP_QUERY_CONTENT_LENGTH,
                    WINHTTP_HEADER_NAME_BY_INDEX,
                    lenBuf,
                    &lenBufSize,
                    WINHTTP_NO_HEADER_INDEX))
            {
                contentLength = _wcstoi64(lenBuf, nullptr, 10);
            }

            std::error_code ec;
            std::filesystem::create_directories(destPath.parent_path(), ec);

            std::ofstream outFile(destPath, std::ios::binary | std::ios::trunc);
            if (!outFile.is_open())
            {
                outError = "Failed to open temporary download file for writing.";
                return false;
            }

            std::vector<char> buf(65536);
            int64_t totalRead = 0;
            int64_t lastReported = 0;

            for (;;)
            {
                if (cancelFlag.load())
                {
                    outFile.close();
                    std::filesystem::remove(destPath, ec);
                    outError = "Download canceled.";
                    return false;
                }

                DWORD avail = 0;
                if (!WinHttpQueryDataAvailable(request.get(), &avail))
                {
                    outError = "Download interrupted while querying data.";
                    return false;
                }
                if (avail == 0)
                {
                    break;
                }

                const DWORD toRead = static_cast<DWORD>(std::min<size_t>(avail, buf.size()));
                DWORD bytesRead = 0;
                if (!WinHttpReadData(request.get(), buf.data(), toRead, &bytesRead))
                {
                    outError = "Download interrupted while reading data.";
                    return false;
                }
                if (bytesRead == 0)
                {
                    break;
                }

                outFile.write(buf.data(), static_cast<std::streamsize>(bytesRead));
                if (!outFile.good())
                {
                    outError = "Failed writing downloaded data to disk.";
                    return false;
                }

                totalRead += bytesRead;
                if (onProgress && (totalRead - lastReported >= 65536 || totalRead == contentLength))
                {
                    lastReported = totalRead;
                    onProgress(totalRead, contentLength);
                }
            }

            outFile.flush();
            outFile.close();
            if (onProgress)
            {
                onProgress(totalRead, contentLength > 0 ? contentLength : totalRead);
            }
            return true;
        }

        bool ComputeFileSha256Hex(const std::filesystem::path& filePath, std::string& outLowerHex, std::string& outError)
        {
            outLowerHex.clear();
            outError.clear();

            BCRYPT_ALG_HANDLE hAlg = nullptr;
            BCRYPT_HASH_HANDLE hHash = nullptr;
            auto cleanup = wil::scope_exit([&]() {
                if (hHash)
                {
                    BCryptDestroyHash(hHash);
                }
                if (hAlg)
                {
                    BCryptCloseAlgorithmProvider(hAlg, 0);
                }
            });

            if (BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0)
            {
                outError = "Failed to initialize SHA-256 provider.";
                return false;
            }

            DWORD hashObjSize = 0;
            DWORD cbData = 0;
            if (BCryptGetProperty(hAlg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&hashObjSize), sizeof(hashObjSize), &cbData, 0) != 0)
            {
                outError = "Failed to query SHA-256 object length.";
                return false;
            }

            std::vector<UCHAR> hashObj(hashObjSize);
            if (BCryptCreateHash(hAlg, &hHash, hashObj.data(), hashObjSize, nullptr, 0, 0) != 0)
            {
                outError = "Failed to create SHA-256 hash.";
                return false;
            }

            std::ifstream inFile(filePath, std::ios::binary);
            if (!inFile.is_open())
            {
                outError = "Failed to open downloaded archive for checksum verification.";
                return false;
            }

            std::vector<char> buf(65536);
            while (inFile.good())
            {
                inFile.read(buf.data(), static_cast<std::streamsize>(buf.size()));
                const std::streamsize got = inFile.gcount();
                if (got > 0)
                {
                    if (BCryptHashData(hHash, reinterpret_cast<PUCHAR>(buf.data()), static_cast<ULONG>(got), 0) != 0)
                    {
                        outError = "Failed hashing downloaded archive.";
                        return false;
                    }
                }
            }

            UCHAR digest[32]{};
            if (BCryptFinishHash(hHash, digest, sizeof(digest), 0) != 0)
            {
                outError = "Failed finalizing SHA-256 hash.";
                return false;
            }

            std::ostringstream hex;
            hex << std::hex << std::setfill('0');
            for (UCHAR b : digest)
            {
                hex << std::setw(2) << static_cast<unsigned int>(b);
            }
            outLowerHex = hex.str();
            return true;
        }

        bool WriteWideFileUtf8(const std::filesystem::path& path, const std::wstring& content)
        {
            const std::string utf8 = WideToUtf8(content);
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            if (!out.is_open())
            {
                return false;
            }
            // Write UTF-8 BOM so Windows PowerShell 5.1 parses UTF-8 cleanly.
            static constexpr unsigned char kBom[3] = { 0xEF, 0xBB, 0xBF };
            out.write(reinterpret_cast<const char*>(kBom), sizeof(kBom));
            out.write(utf8.data(), static_cast<std::streamsize>(utf8.size()));
            return out.good();
        }

        bool LaunchDetachedPowerShellScript(const std::filesystem::path& scriptPath, std::string& outError)
        {
            wchar_t sysDir[MAX_PATH]{};
            std::wstring psExe = L"powershell.exe";
            if (GetSystemDirectoryW(sysDir, MAX_PATH) > 0)
            {
                const std::filesystem::path fullPs = std::filesystem::path(sysDir) / L"WindowsPowerShell" / L"v1.0" / L"powershell.exe";
                std::error_code ec;
                if (std::filesystem::exists(fullPs, ec))
                {
                    psExe = fullPs.wstring();
                }
            }

            std::wstring cmdLine = L"\"";
            cmdLine += psExe;
            cmdLine += L"\" -NoProfile -NonInteractive -ExecutionPolicy Bypass -WindowStyle Hidden -File \"";
            cmdLine += scriptPath.wstring();
            cmdLine += L"\"";

            STARTUPINFOW si{};
            si.cb = sizeof(si);
            si.dwFlags = STARTF_USESHOWWINDOW;
            si.wShowWindow = SW_HIDE;

            PROCESS_INFORMATION pi{};
            std::vector<wchar_t> mutableCmd(cmdLine.begin(), cmdLine.end());
            mutableCmd.push_back(L'\0');

            // Note: CREATE_NO_WINDOW and DETACHED_PROCESS are mutually exclusive on Windows.
            const DWORD flags = CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP;
            const BOOL ok = CreateProcessW(
                nullptr,
                mutableCmd.data(),
                nullptr,
                nullptr,
                FALSE,
                flags,
                nullptr,
                nullptr,
                &si,
                &pi);
            if (!ok)
            {
                outError = "Failed to launch update helper (error " + std::to_string(GetLastError()) + ").";
                return false;
            }

            Logger::info(L"Launched update swapper (PID {}): {}", pi.dwProcessId, scriptPath.wstring());
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            return true;
        }
    }

    std::string GetHardwareArchTag()
    {
        USHORT processMachine = IMAGE_FILE_MACHINE_UNKNOWN;
        USHORT nativeMachine = IMAGE_FILE_MACHINE_UNKNOWN;
        if (IsWow64Process2(GetCurrentProcess(), &processMachine, &nativeMachine) != FALSE)
        {
            if (nativeMachine == IMAGE_FILE_MACHINE_ARM64)
            {
                return "ARM64";
            }
            if (nativeMachine == IMAGE_FILE_MACHINE_AMD64)
            {
                return "x64";
            }
        }
        return (get_current_architecture() == version_architecture::arm) ? "ARM64" : "x64";
    }

    UpdaterController::~UpdaterController()
    {
        CancelAndJoin();
    }

    void UpdaterController::JoinWorkerIfFinished()
    {
        if (!m_workerRunning.load() && m_worker.joinable())
        {
            m_worker.join();
        }
    }

    void UpdaterController::JoinWorker()
    {
        if (m_worker.joinable())
        {
            m_worker.join();
        }
    }

    void UpdaterController::CancelAndJoin()
    {
        m_cancelRequested.store(true);
        JoinWorker();
        m_cancelRequested.store(false);
    }

    void UpdaterController::NotifyUi(HWND hwnd) noexcept
    {
        if (hwnd != nullptr && IsWindow(hwnd))
        {
            PostMessageW(hwnd, WM_APP_UPDATER_STATE_CHANGED, 0, 0);
        }
    }

    UpdateSnapshot UpdaterController::GetSnapshot() const
    {
        std::scoped_lock lock(m_mutex);
        return m_snapshot;
    }

    bool UpdaterController::IsBusy() const noexcept
    {
        return m_workerRunning.load();
    }

    void UpdaterController::StartCheck(HWND notifyHwnd, std::string currentVersionUtf8)
    {
        if (m_workerRunning.load())
        {
            return;
        }
        JoinWorkerIfFinished();
        m_cancelRequested.store(false);

        {
            std::scoped_lock lock(m_mutex);
            m_snapshot = {};
            m_snapshot.phase = UpdatePhase::Checking;
            m_snapshot.currentVersion = currentVersionUtf8;
            m_snapshot.statusMessage = "Contacting GitHub Releases...";
        }
        m_workerRunning.store(true);
        NotifyUi(notifyHwnd);

        m_worker = std::thread([this, notifyHwnd, currentVersion = std::move(currentVersionUtf8)]() {
            auto done = wil::scope_exit([&]() {
                m_workerRunning.store(false);
                NotifyUi(notifyHwnd);
            });

            const std::string apiUrl =
                "https://api.github.com/repos/" +
                std::string(kDefaultRepoOwner) + "/" +
                std::string(kDefaultRepoName) + "/releases/latest";
            const std::wstring ua = L"TailoredPowerToys/" + Utf8ToWide(currentVersion);

            std::string jsonBody;
            DWORD statusCode = 0;
            std::string error;
            if (!HttpGetToString(apiUrl, ua, m_cancelRequested, jsonBody, statusCode, error))
            {
                Logger::warn(L"Update check failed: {}", Utf8ToWide(error));
                std::scoped_lock lock(m_mutex);
                m_snapshot.phase = UpdatePhase::Error;
                m_snapshot.errorMessage = error;
                return;
            }

            GitHubReleaseInfo release{};
            if (!ParseGitHubReleaseJson(jsonBody, GetCurrentArchTag(), release, error))
            {
                Logger::warn(L"Update check parse failed: {}", Utf8ToWide(error));
                std::scoped_lock lock(m_mutex);
                m_snapshot.phase = UpdatePhase::Error;
                m_snapshot.errorMessage = error;
                return;
            }

            const int cmp = CompareSemVerStrings(currentVersion, release.tagName);
            std::scoped_lock lock(m_mutex);
            m_snapshot.release = std::move(release);
            if (cmp < 0)
            {
                m_snapshot.phase = UpdatePhase::UpdateAvailable;
                m_snapshot.statusMessage = "New release available.";
            }
            else
            {
                m_snapshot.phase = UpdatePhase::UpToDate;
                m_snapshot.statusMessage = "You are running the latest version.";
            }
        });
    }

    void UpdaterController::StartDownloadAndInstall(HWND notifyHwnd, std::wstring installDir)
    {
        if (m_workerRunning.load())
        {
            return;
        }
        JoinWorkerIfFinished();
        m_cancelRequested.store(false);

        GitHubReleaseInfo releaseCopy;
        std::string currentVersion;
        {
            std::scoped_lock lock(m_mutex);
            if (m_snapshot.release.zipDownloadUrl.empty())
            {
                m_snapshot.phase = UpdatePhase::Error;
                m_snapshot.errorMessage = "No release package selected.";
                NotifyUi(notifyHwnd);
                return;
            }
            releaseCopy = m_snapshot.release;
            currentVersion = m_snapshot.currentVersion;
            m_snapshot.phase = UpdatePhase::Downloading;
            m_snapshot.bytesDownloaded = 0;
            m_snapshot.totalBytes = releaseCopy.zipSizeBytes;
            m_snapshot.verifiedSha256 = false;
            m_snapshot.errorMessage.clear();
            m_snapshot.statusMessage = "Downloading " + releaseCopy.zipAssetName + "...";
        }

        m_workerRunning.store(true);
        NotifyUi(notifyHwnd);

        m_worker = std::thread([this, notifyHwnd, installDir = std::move(installDir), release = std::move(releaseCopy), currentVersion = std::move(currentVersion)]() {
            auto done = wil::scope_exit([&]() {
                m_workerRunning.store(false);
                NotifyUi(notifyHwnd);
            });

            std::error_code ec;
            const std::filesystem::path updateRoot = std::filesystem::temp_directory_path(ec) / L"TailoredPowerToys-Update";
            std::filesystem::create_directories(updateRoot, ec);

            const std::filesystem::path zipPath = updateRoot / Utf8ToWide(release.zipAssetName);
            const std::filesystem::path stagingDir = updateRoot / L"staging";
            const std::filesystem::path scriptPath = updateRoot / L"apply-update.ps1";
            const std::filesystem::path logPath = updateRoot / L"update.log";
            const std::wstring ua = L"TailoredPowerToys/" + Utf8ToWide(currentVersion);

            std::string error;
            const bool downloaded = HttpDownloadToFile(
                release.zipDownloadUrl,
                ua,
                zipPath,
                m_cancelRequested,
                [this, notifyHwnd](int64_t got, int64_t total) {
                    {
                        std::scoped_lock lock(m_mutex);
                        m_snapshot.bytesDownloaded = got;
                        if (total > 0)
                        {
                            m_snapshot.totalBytes = total;
                        }
                    }
                    NotifyUi(notifyHwnd);
                },
                error);

            if (!downloaded)
            {
                Logger::error(L"Update download failed: {}", Utf8ToWide(error));
                std::scoped_lock lock(m_mutex);
                m_snapshot.phase = UpdatePhase::Error;
                m_snapshot.errorMessage = error;
                return;
            }

            bool verified = false;
            if (!release.sha256DownloadUrl.empty())
            {
                {
                    std::scoped_lock lock(m_mutex);
                    m_snapshot.phase = UpdatePhase::Verifying;
                    m_snapshot.statusMessage = "Verifying SHA-256 checksum...";
                }
                NotifyUi(notifyHwnd);

                std::string shaText;
                DWORD shaStatus = 0;
                if (!HttpGetToString(release.sha256DownloadUrl, ua, m_cancelRequested, shaText, shaStatus, error))
                {
                    std::scoped_lock lock(m_mutex);
                    m_snapshot.phase = UpdatePhase::Error;
                    m_snapshot.errorMessage = "Failed downloading checksum file: " + error;
                    return;
                }

                std::string expectedHex;
                if (!TryParseSha256Text(shaText, expectedHex))
                {
                    std::scoped_lock lock(m_mutex);
                    m_snapshot.phase = UpdatePhase::Error;
                    m_snapshot.errorMessage = "Checksum file format is invalid.";
                    return;
                }

                std::string actualHex;
                if (!ComputeFileSha256Hex(zipPath, actualHex, error))
                {
                    std::scoped_lock lock(m_mutex);
                    m_snapshot.phase = UpdatePhase::Error;
                    m_snapshot.errorMessage = error;
                    return;
                }

                if (actualHex != expectedHex)
                {
                    std::filesystem::remove(zipPath, ec);
                    std::scoped_lock lock(m_mutex);
                    m_snapshot.phase = UpdatePhase::Error;
                    m_snapshot.errorMessage = "SHA-256 checksum mismatch! Download aborted.";
                    return;
                }
                verified = true;
            }

            const std::wstring script = BuildSwapperPowerShellScript(
                zipPath.wstring(),
                installDir,
                stagingDir.wstring(),
                logPath.wstring());

            if (!WriteWideFileUtf8(scriptPath, script))
            {
                std::scoped_lock lock(m_mutex);
                m_snapshot.phase = UpdatePhase::Error;
                m_snapshot.errorMessage = "Failed to write update swapper script.";
                return;
            }

            if (!LaunchDetachedPowerShellScript(scriptPath, error))
            {
                std::scoped_lock lock(m_mutex);
                m_snapshot.phase = UpdatePhase::Error;
                m_snapshot.errorMessage = error;
                return;
            }

            {
                std::scoped_lock lock(m_mutex);
                m_snapshot.verifiedSha256 = verified;
                m_snapshot.phase = UpdatePhase::LaunchingSwapper;
                m_snapshot.statusMessage = "Applying update and restarting PowerToys...";
            }
        });
    }
}
