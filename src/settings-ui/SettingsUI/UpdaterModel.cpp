#include "UpdaterModel.h"
#include "JsonDoc.h"

#include <algorithm>
#include <cctype>
#include <sstream>

namespace SettingsGui::Updater
{
    namespace
    {
        std::string ToLowerAscii(std::string_view input)
        {
            std::string out(input);
            for (char& ch : out)
            {
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            }
            return out;
        }

        bool EndsWithInsensitive(std::string_view str, std::string_view suffix)
        {
            if (suffix.size() > str.size())
            {
                return false;
            }
            const size_t offset = str.size() - suffix.size();
            for (size_t i = 0; i < suffix.size(); ++i)
            {
                const unsigned char a = static_cast<unsigned char>(str[offset + i]);
                const unsigned char b = static_cast<unsigned char>(suffix[i]);
                if (std::tolower(a) != std::tolower(b))
                {
                    return false;
                }
            }
            return true;
        }

        bool ContainsInsensitive(std::string_view haystack, std::string_view needle)
        {
            if (needle.empty())
            {
                return true;
            }
            const std::string h = ToLowerAscii(haystack);
            const std::string n = ToLowerAscii(needle);
            return h.find(n) != std::string::npos;
        }

        constexpr bool IsHexDigit(char ch) noexcept
        {
            return (ch >= '0' && ch <= '9') ||
                   (ch >= 'a' && ch <= 'f') ||
                   (ch >= 'A' && ch <= 'F');
        }

        std::wstring EscapePowerShellSingleQuoted(const std::wstring& value)
        {
            std::wstring escaped;
            escaped.reserve(value.size() + 8);
            for (wchar_t ch : value)
            {
                if (ch == L'\'')
                {
                    escaped.append(L"''");
                }
                else
                {
                    escaped.push_back(ch);
                }
            }
            return escaped;
        }
    }

    bool TryParseSemVer(std::string_view text, SemVer& outVer) noexcept
    {
        size_t pos = 0;
        while (pos < text.size() && std::isspace(static_cast<unsigned char>(text[pos])))
        {
            ++pos;
        }
        if (pos < text.size() && (text[pos] == 'v' || text[pos] == 'V'))
        {
            ++pos;
        }

        int parts[3] = { 0, 0, 0 };
        int partCount = 0;
        while (partCount < 3 && pos < text.size())
        {
            if (!std::isdigit(static_cast<unsigned char>(text[pos])))
            {
                return false;
            }

            int64_t val = 0;
            while (pos < text.size() && std::isdigit(static_cast<unsigned char>(text[pos])))
            {
                val = val * 10 + (static_cast<int64_t>(text[pos]) - static_cast<int64_t>('0'));
                if (val > 1000000)
                {
                    return false;
                }
                ++pos;
            }
            parts[partCount++] = static_cast<int>(val);

            if (partCount < 3)
            {
                if (pos >= text.size() || text[pos] != '.')
                {
                    break;
                }
                ++pos;
            }
        }

        if (partCount < 2)
        {
            return false;
        }

        outVer.major = parts[0];
        outVer.minor = parts[1];
        outVer.patch = parts[2];
        return true;
    }

    int CompareSemVer(const SemVer& a, const SemVer& b) noexcept
    {
        if (a.major != b.major)
        {
            return (a.major < b.major) ? -1 : 1;
        }
        if (a.minor != b.minor)
        {
            return (a.minor < b.minor) ? -1 : 1;
        }
        if (a.patch != b.patch)
        {
            return (a.patch < b.patch) ? -1 : 1;
        }
        return 0;
    }

    int CompareSemVerStrings(std::string_view current, std::string_view latest) noexcept
    {
        SemVer curVer{};
        SemVer latVer{};
        if (!TryParseSemVer(current, curVer) || !TryParseSemVer(latest, latVer))
        {
            return 0;
        }
        return CompareSemVer(curVer, latVer);
    }

    bool ParseGitHubReleaseJson(
        std::string_view jsonUtf8,
        std::string_view archTag,
        GitHubReleaseInfo& outInfo,
        std::string& outError)
    {
        outInfo = {};
        outError.clear();

        JsonValue root;
        if (!ParseJsonDocument(jsonUtf8, root) || root.type != JsonType::Object)
        {
            outError = "Invalid JSON response from GitHub Releases API.";
            return false;
        }

        if (const JsonValue* tagField = root.FindObjectField("tag_name"))
        {
            tagField->TryGetString(outInfo.tagName);
        }
        if (outInfo.tagName.empty())
        {
            if (const JsonValue* msgField = root.FindObjectField("message"))
            {
                std::string apiMsg;
                if (msgField->TryGetString(apiMsg) && !apiMsg.empty())
                {
                    outError = "GitHub API: " + apiMsg;
                    return false;
                }
            }
            outError = "Release response is missing tag_name.";
            return false;
        }

        if (const JsonValue* nameField = root.FindObjectField("name"))
        {
            nameField->TryGetString(outInfo.releaseName);
        }
        if (outInfo.releaseName.empty())
        {
            outInfo.releaseName = outInfo.tagName;
        }

        if (const JsonValue* bodyField = root.FindObjectField("body"))
        {
            bodyField->TryGetString(outInfo.body);
        }
        if (const JsonValue* htmlUrlField = root.FindObjectField("html_url"))
        {
            htmlUrlField->TryGetString(outInfo.htmlUrl);
        }
        if (const JsonValue* pubField = root.FindObjectField("published_at"))
        {
            pubField->TryGetString(outInfo.publishedAt);
        }

        const JsonValue* assetsField = root.FindObjectField("assets");
        if (assetsField == nullptr || assetsField->type != JsonType::Array)
        {
            outError = "Release contains no downloadable assets.";
            return false;
        }

        struct AssetCandidate
        {
            std::string name;
            std::string url;
            int64_t size = 0;
        };

        std::vector<AssetCandidate> zipAssets;
        std::vector<AssetCandidate> shaAssets;

        for (const JsonValue& item : assetsField->arrayValue)
        {
            if (item.type != JsonType::Object)
            {
                continue;
            }
            AssetCandidate cand{};
            if (const JsonValue* n = item.FindObjectField("name"))
            {
                n->TryGetString(cand.name);
            }
            if (const JsonValue* u = item.FindObjectField("browser_download_url"))
            {
                u->TryGetString(cand.url);
            }
            if (const JsonValue* s = item.FindObjectField("size"))
            {
                s->TryGetInt64(cand.size);
            }

            if (cand.name.empty() || cand.url.empty())
            {
                continue;
            }

            if (EndsWithInsensitive(cand.name, ".zip"))
            {
                zipAssets.push_back(std::move(cand));
            }
            else if (EndsWithInsensitive(cand.name, ".sha256"))
            {
                shaAssets.push_back(std::move(cand));
            }
        }

        const AssetCandidate* chosenZip = nullptr;
        for (const auto& z : zipAssets)
        {
            if (ContainsInsensitive(z.name, archTag))
            {
                chosenZip = &z;
                break;
            }
        }
        if (chosenZip == nullptr && zipAssets.size() == 1)
        {
            chosenZip = &zipAssets[0];
        }

        if (chosenZip == nullptr)
        {
            outError = "No matching .zip package found for this architecture in the release.";
            return false;
        }

        outInfo.zipAssetName = chosenZip->name;
        outInfo.zipDownloadUrl = chosenZip->url;
        outInfo.zipSizeBytes = chosenZip->size;

        const std::string expectedShaName = chosenZip->name + ".sha256";
        for (const auto& s : shaAssets)
        {
            if (ToLowerAscii(s.name) == ToLowerAscii(expectedShaName))
            {
                outInfo.sha256AssetName = s.name;
                outInfo.sha256DownloadUrl = s.url;
                break;
            }
        }
        if (outInfo.sha256DownloadUrl.empty())
        {
            for (const auto& s : shaAssets)
            {
                if (ContainsInsensitive(s.name, archTag))
                {
                    outInfo.sha256AssetName = s.name;
                    outInfo.sha256DownloadUrl = s.url;
                    break;
                }
            }
        }

        return true;
    }

    std::string PlainReleaseNotes(std::string_view markdown)
    {
        std::string text;
        text.reserve(markdown.size());
        bool lineStart = true;
        for (size_t i = 0; i < markdown.size(); ++i)
        {
            const char c = markdown[i];
            if (lineStart && c == '#')
            {
                const size_t end = markdown.find_first_not_of('#', i);
                if (end != std::string_view::npos && markdown[end] == ' ')
                {
                    i = end; // Skips the space too.
                    lineStart = false;
                    continue;
                }
            }
            lineStart = c == '\n';
            if (c == '*' && i + 1 < markdown.size() && markdown[i + 1] == '*')
            {
                ++i;
            }
            else if (c != '`' && c != '\r')
            {
                text.push_back(c);
            }
        }
        return text;
    }

    bool TryParseSha256Text(std::string_view text, std::string& outLowerHex)
    {
        outLowerHex.clear();
        size_t runStart = 0;
        size_t runLen = 0;
        for (size_t i = 0; i <= text.size(); ++i)
        {
            const bool isHex = (i < text.size()) && IsHexDigit(text[i]);
            if (isHex)
            {
                if (runLen == 0)
                {
                    runStart = i;
                }
                ++runLen;
            }
            else
            {
                if (runLen == 64)
                {
                    outLowerHex = ToLowerAscii(text.substr(runStart, 64));
                    return true;
                }
                runLen = 0;
            }
        }
        return false;
    }

    std::wstring BuildSwapperPowerShellScript(
        const std::wstring& zipPath,
        const std::wstring& installDir,
        const std::wstring& stagingDir,
        const std::wstring& logPath)
    {
        const std::wstring qZip = EscapePowerShellSingleQuoted(zipPath);
        const std::wstring qInstall = EscapePowerShellSingleQuoted(installDir);
        const std::wstring qStaging = EscapePowerShellSingleQuoted(stagingDir);
        const std::wstring qLog = EscapePowerShellSingleQuoted(logPath);

        std::wostringstream ss;
        ss << L"$ErrorActionPreference = 'Stop'\n";
        ss << L"$zipPath = '" << qZip << L"'\n";
        ss << L"$installDir = '" << qInstall << L"'\n";
        ss << L"$stagingDir = '" << qStaging << L"'\n";
        ss << L"$logPath = '" << qLog << L"'\n";
        ss << LR"PS(
function Write-Log([string]$msg) {
    $ts = (Get-Date).ToString('yyyy-MM-dd HH:mm:ss')
    Add-Content -Path $logPath -Value "[$ts] $msg" -Encoding UTF8 -ErrorAction SilentlyContinue
}

try {
    Write-Log "Updater swapper started. InstallDir=$installDir"
    $normInstall = (Resolve-Path -LiteralPath $installDir).Path.TrimEnd('\', '/') + '\'

    # Wait for PowerToys processes in the target directory to exit cleanly.
    $deadline = (Get-Date).AddSeconds(30)
    $forceAfter = (Get-Date).AddSeconds(8)
    while ((Get-Date) -lt $deadline) {
        $running = @(Get-Process -Name 'PowerToys*' -ErrorAction SilentlyContinue | Where-Object {
            try {
                $p = $_.MainModule.FileName
                $p -and $p.StartsWith($normInstall, [System.StringComparison]::OrdinalIgnoreCase)
            } catch {
                $false
            }
        })
        if ($running.Count -eq 0) {
            break
        }
        if ((Get-Date) -ge $forceAfter) {
            foreach ($proc in $running) {
                Write-Log "Force-stopping lingering process $($proc.ProcessName) (PID $($proc.Id))"
                Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue
            }
        }
        Start-Sleep -Milliseconds 300
    }

    if (Test-Path -LiteralPath $stagingDir) {
        Remove-Item -LiteralPath $stagingDir -Recurse -Force -ErrorAction SilentlyContinue
    }
    New-Item -ItemType Directory -Path $stagingDir -Force | Out-Null

    Write-Log "Extracting $zipPath to $stagingDir"
    Expand-Archive -LiteralPath $zipPath -DestinationPath $stagingDir -Force

    # Best-effort cleanup of locked files moved aside by a previous update.
    Get-ChildItem -LiteralPath $installDir -Recurse -File -Filter '*.update-old' -ErrorAction SilentlyContinue | ForEach-Object {
        Remove-Item -LiteralPath $_.FullName -Force -ErrorAction SilentlyContinue
    }

    # Copy all extracted files over the install directory. If a destination file is locked
    # (for example a shell extension DLL still loaded in explorer.exe), rename it aside
    # in the same directory so the new file can be placed cleanly.
    $stagingFull = (Resolve-Path -LiteralPath $stagingDir).Path.TrimEnd('\', '/')
    $files = Get-ChildItem -LiteralPath $stagingFull -Recurse -File
    Write-Log "Copying $($files.Count) files into $installDir"
    $stamp = (Get-Date).ToString('yyyyMMddHHmmss')
    foreach ($f in $files) {
        $rel = $f.FullName.Substring($stagingFull.Length).TrimStart('\', '/')
        $dest = Join-Path $installDir $rel
        $destParent = Split-Path -Path $dest -Parent
        if (-not (Test-Path -LiteralPath $destParent)) {
            New-Item -ItemType Directory -Path $destParent -Force | Out-Null
        }
        $copied = $false
        for ($attempt = 1; $attempt -le 10; $attempt++) {
            try {
                Copy-Item -LiteralPath $f.FullName -Destination $dest -Force
                $copied = $true
                break
            } catch {
                if ($attempt -ge 3 -and (Test-Path -LiteralPath $dest)) {
                    $aside = "$dest.$stamp.update-old"
                    try {
                        Move-Item -LiteralPath $dest -Destination $aside -Force
                        Write-Log "Moved locked file aside: $rel -> $(Split-Path -Leaf $aside)"
                        Copy-Item -LiteralPath $f.FullName -Destination $dest -Force
                        $copied = $true
                        break
                    } catch {
                        # Fall through to retry
                    }
                }
                if ($attempt -eq 10) { throw }
                Start-Sleep -Milliseconds 300
            }
        }
    }

    Write-Log "Cleaning up temporary files"
    Remove-Item -LiteralPath $stagingDir -Recurse -Force -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $zipPath -Force -ErrorAction SilentlyContinue

    $runnerExe = Join-Path $installDir 'PowerToys.exe'
    if (Test-Path -LiteralPath $runnerExe) {
        Write-Log "Relaunching $runnerExe"
        Start-Process -FilePath $runnerExe -WorkingDirectory $installDir
    } else {
        Write-Log "WARNING: $runnerExe not found after update."
    }
    Write-Log "Update completed successfully."
} catch {
    Write-Log "ERROR: $($_.Exception.Message)"
    try {
        $wshell = New-Object -ComObject WScript.Shell
        $wshell.Popup("Tailored PowerToys update failed:`n$($_.Exception.Message)`n`nLog: $logPath", 0, "Tailored PowerToys Update", 16) | Out-Null
    } catch {}
    $runnerExe = Join-Path $installDir 'PowerToys.exe'
    if (Test-Path -LiteralPath $runnerExe) {
        Write-Log "Relaunching existing $runnerExe after error"
        Start-Process -FilePath $runnerExe -WorkingDirectory $installDir -ErrorAction SilentlyContinue
    }
    exit 1
}
)PS";
        return ss.str();
    }
}
