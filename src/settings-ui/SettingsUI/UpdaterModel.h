#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace SettingsGui::Updater
{
    inline constexpr std::string_view kDefaultRepoOwner = "YongHee-Kim";
    inline constexpr std::string_view kDefaultRepoName = "TailoredPowerToys";

    struct SemVer
    {
        int major = 0;
        int minor = 0;
        int patch = 0;
    };

    struct GitHubReleaseInfo
    {
        std::string tagName;
        std::string releaseName;
        std::string body;
        std::string htmlUrl;
        std::string publishedAt;
        std::string zipAssetName;
        std::string zipDownloadUrl;
        int64_t zipSizeBytes = 0;
        std::string sha256AssetName;
        std::string sha256DownloadUrl;
    };

    bool TryParseSemVer(std::string_view text, SemVer& outVer) noexcept;
    int CompareSemVer(const SemVer& a, const SemVer& b) noexcept;
    // Returns < 0 if current < latest (update available), 0 if equal, > 0 if current > latest.
    // Returns 0 if either string cannot be parsed.
    int CompareSemVerStrings(std::string_view current, std::string_view latest) noexcept;

    bool ParseGitHubReleaseJson(
        std::string_view jsonUtf8,
        std::string_view archTag,
        GitHubReleaseInfo& outInfo,
        std::string& outError);

    bool TryParseSha256Text(std::string_view text, std::string& outLowerHex);

    // Release notes without the Markdown marks for headings, bold and code.
    std::string PlainReleaseNotes(std::string_view markdown);

    std::wstring BuildSwapperPowerShellScript(
        const std::wstring& zipPath,
        const std::wstring& installDir,
        const std::wstring& stagingDir,
        const std::wstring& logPath);
}
