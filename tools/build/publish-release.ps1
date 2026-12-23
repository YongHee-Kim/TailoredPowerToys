#Requires -Version 5.1
<#
.SYNOPSIS
Builds, signs, packages, versions, tags, and publishes a Tailored PowerToys release (x64 + ARM64) to GitHub Releases.

.DESCRIPTION
Automates the full Semantic Versioning release pipeline for Tailored PowerToys:
  1. Computes the next SemVer version (starting at 1.0.0; Major on explicit request,
     Minor when a new module is added, Patch for all other changes).
  2. Updates src\Version.props.
  3. Builds PowerToys.slnx in Release configuration for each target platform (default: x64 and ARM64)
     via tools\build\build.ps1.
  4. Signs all PowerToys*.exe and PowerToys*.dll binaries with this PC's code-signing
     certificate (CN=PowerToys Dev...) via signtool.exe and exports the public .cer.
  5. Packages clean portable .zip + .sha256 checksums for each platform into artifacts\releases\v<Version>\.
  6. Commits src\Version.props, creates annotated git tag v<Version>, pushes branch & tag,
     and creates the GitHub Release with all assets via `gh release create`.

.PARAMETER Bump
SemVer component to bump: 'patch' (default), 'minor', 'major', or 'none'.
Ignored if -Version is explicitly specified.

.PARAMETER Version
Explicit target version (e.g., '1.0.0' or '2.0.0'). Overrides -Bump.

.PARAMETER Platforms
Target platforms to build and package. Defaults to @('x64', 'ARM64').

.PARAMETER CertThumbprint
Optional thumbprint of the code-signing certificate in Cert:\CurrentUser\My or Cert:\LocalMachine\My.
Defaults to auto-detecting the valid 'CN=PowerToys Dev*' code-signing certificate.

.PARAMETER ReleaseNotes
Optional release notes markdown string. If omitted, generated from git commits since the previous v* tag.

.PARAMETER SkipBuild
Skip running MSBuild (use existing Release binaries).

.PARAMETER SkipSign
Skip Authenticode code signing (not recommended for published releases).

.PARAMETER SkipPush
Build, sign, and package locally without committing, tagging, pushing, or creating a GitHub Release.

.PARAMETER AllowDirty
Allow running with uncommitted changes in the git working tree.

.PARAMETER DryRun
Print the computed version and planned steps without making any changes.
#>
[CmdletBinding()]
param(
    [ValidateSet('patch', 'minor', 'major', 'none')]
    [string]$Bump = 'patch',

    [string]$Version = '',

    [ValidateSet('x64', 'ARM64')]
    [string[]]$Platforms = @('x64', 'ARM64'),

    [string]$CertThumbprint = '',

    [string]$ReleaseNotes = '',

    [switch]$SkipBuild,
    [switch]$SkipSign,
    [switch]$SkipPush,
    [switch]$AllowDirty,
    [switch]$DryRun
)

$ErrorActionPreference = 'Stop'

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).ProviderPath
$versionPropsPath = Join-Path $repoRoot 'src\Version.props'
$buildScriptPath = Join-Path $repoRoot 'tools\build\build.ps1'

function Get-CurrentPropsVersion {
    param([string]$PropsPath)
    [xml]$xml = Get-Content -Path $PropsPath -Raw
    $ver = $xml.Project.PropertyGroup.Version
    if (-not $ver) {
        throw "Could not read <Version> from $PropsPath"
    }
    return $ver.Trim()
}

function Resolve-NextSemVer {
    param(
        [string]$CurrentVersion,
        [string]$BumpKind,
        [string]$ExplicitVersion
    )
    if ($ExplicitVersion) {
        if ($ExplicitVersion -notmatch '^\d+\.\d+\.\d+$') {
            throw "Explicit -Version '$ExplicitVersion' must match SemVer 'MAJOR.MINOR.PATCH' (e.g. 1.0.0)."
        }
        return $ExplicitVersion
    }

    if ($CurrentVersion -notmatch '^(\d+)\.(\d+)\.(\d+)') {
        throw "Current Version '$CurrentVersion' in Version.props is not valid SemVer."
    }
    $maj = [int]$Matches[1]
    $min = [int]$Matches[2]
    $pat = [int]$Matches[3]

    # First release transitions from pre-1.0 (e.g. 0.0.1) to 1.0.0.
    if ($maj -lt 1 -and $BumpKind -ne 'none') {
        return '1.0.0'
    }

    switch ($BumpKind) {
        'major' { return "$($maj + 1).0.0" }
        'minor' { return "$maj.$($min + 1).0" }
        'patch' { return "$maj.$min.$($pat + 1)" }
        'none'  { return "$maj.$min.$pat" }
    }
}

function Set-PropsVersion {
    param([string]$PropsPath, [string]$NewVersion)
    $content = Get-Content -Path $PropsPath -Raw
    $updated = [regex]::Replace($content, '<Version>[^<]+</Version>', "<Version>$NewVersion</Version>", 1)
    if ($updated -eq $content) {
        Write-Host "[VERSION] Version.props already at $NewVersion"
        return
    }
    Set-Content -Path $PropsPath -Value $updated -Encoding UTF8 -NoNewline
    Write-Host "[VERSION] Updated src\Version.props -> $NewVersion" -ForegroundColor Cyan
}

function Find-SignTool {
    $candidates = @(
        "${env:ProgramFiles(x86)}\Windows Kits\10\bin\*\x64\signtool.exe",
        "${env:ProgramFiles}\Windows Kits\10\bin\*\x64\signtool.exe",
        "${env:ProgramFiles(x86)}\Windows Kits\10\bin\*\x86\signtool.exe"
    )
    foreach ($pattern in $candidates) {
        $found = Get-ChildItem $pattern -ErrorAction SilentlyContinue |
                 Sort-Object FullName -Descending |
                 Select-Object -First 1
        if ($found) {
            return $found.FullName
        }
    }
    throw "signtool.exe not found in Windows Kits. Install the Windows 10/11 SDK."
}

function Find-SigningCert {
    param([string]$PreferredThumbprint)
    $stores = @('Cert:\CurrentUser\My', 'Cert:\LocalMachine\My')

    if ($PreferredThumbprint) {
        $clean = ($PreferredThumbprint -replace '\s+', '').ToUpperInvariant()
        foreach ($store in $stores) {
            $cert = Get-ChildItem $store -ErrorAction SilentlyContinue |
                    Where-Object { $_.Thumbprint -eq $clean -and $_.HasPrivateKey } |
                    Select-Object -First 1
            if ($cert) { return $cert }
        }
        throw "Signing certificate with thumbprint '$PreferredThumbprint' (with private key) not found."
    }

    $now = Get-Date
    foreach ($store in $stores) {
        $cert = Get-ChildItem $store -CodeSigningCert -ErrorAction SilentlyContinue |
                Where-Object { $_.HasPrivateKey -and $_.NotAfter -gt $now -and $_.Subject -like '*PowerToys Dev*' } |
                Sort-Object NotAfter -Descending |
                Select-Object -First 1
        if ($cert) { return $cert }
    }

    foreach ($store in $stores) {
        $cert = Get-ChildItem $store -CodeSigningCert -ErrorAction SilentlyContinue |
                Where-Object { $_.HasPrivateKey -and $_.NotAfter -gt $now } |
                Sort-Object NotAfter -Descending |
                Select-Object -First 1
        if ($cert) { return $cert }
    }

    throw "No valid code-signing certificate with a private key found in CurrentUser\My or LocalMachine\My."
}

function Invoke-SignBinaries {
    param(
        [string]$SignToolPath,
        [System.Security.Cryptography.X509Certificates.X509Certificate2]$Cert,
        [string[]]$FilePaths
    )
    if ($FilePaths.Count -eq 0) {
        return
    }
    $thumb = $Cert.Thumbprint
    $storeFlag = if ($Cert.PSParentPath -like '*LocalMachine*') { '/sm' } else { '' }

    $baseArgs = @('sign', '/fd', 'SHA256', '/sha1', $thumb)
    if ($storeFlag) { $baseArgs += $storeFlag }

    # Try with DigiCert RFC-3161 timestamp server first; fall back to local signing if offline.
    $tsArgs = $baseArgs + @('/tr', 'http://timestamp.digicert.com', '/td', 'SHA256') + $FilePaths
    Write-Host "[SIGN] Signing $($FilePaths.Count) binaries with $($Cert.Subject) ($thumb)..." -ForegroundColor Cyan
    & $SignToolPath @tsArgs | Out-Host
    if ($LASTEXITCODE -ne 0) {
        Write-Warning "[SIGN] Timestamped signing failed (exit $LASTEXITCODE); retrying without timestamp server..."
        $fallbackArgs = $baseArgs + $FilePaths
        & $SignToolPath @fallbackArgs | Out-Host
        if ($LASTEXITCODE -ne 0) {
            throw "signtool.exe failed with exit code $LASTEXITCODE"
        }
    }

    # Verify every signed binary has a signature matching our cert.
    foreach ($f in $FilePaths) {
        $sig = Get-AuthenticodeSignature -FilePath $f
        if (-not $sig.SignerCertificate -or $sig.SignerCertificate.Thumbprint -ne $thumb) {
            throw "Signature verification failed for $f (Status=$($sig.Status))"
        }
    }
    Write-Host "[SIGN] Verified signatures on all $($FilePaths.Count) binaries." -ForegroundColor Green
}

function Build-AutoReleaseNotes {
    param([string]$TargetVersion, [string[]]$BuiltPlatforms)
    Push-Location $repoRoot
    try {
        $lastTag = (git tag -l 'v*' --sort=-v:refname | Select-Object -First 1)
        if ($lastTag) {
            $logLines = git log "$lastTag..HEAD" --pretty=format:"- %s (%h)" --no-merges
        } else {
            $logLines = git log -n 20 --pretty=format:"- %s (%h)" --no-merges
        }
        $changes = if ($logLines) { ($logLines -join "`n") } else { "- Release v$TargetVersion" }
        $platList = ($BuiltPlatforms -join ', ')
        return @"
## Tailored PowerToys v$TargetVersion

**Platforms:** $platList

### Changes
$changes

### Code Signing
All binaries are code-signed with the Tailored PowerToys certificate (`TailoredPowerToys-SigningCert.cer`).
"@
    } finally {
        Pop-Location
    }
}

# --- Main ---

Push-Location $repoRoot
try {
    $currentVer = Get-CurrentPropsVersion -PropsPath $versionPropsPath
    $nextVer = Resolve-NextSemVer -CurrentVersion $currentVer -BumpKind $Bump -ExplicitVersion $Version
    $tagName = "v$nextVer"
    $branchName = (git rev-parse --abbrev-ref HEAD).Trim()

    # Deduplicate platforms while preserving order.
    $targetPlatforms = @($Platforms | Select-Object -Unique)

    Write-Host "========================================" -ForegroundColor Cyan
    Write-Host " Tailored PowerToys Release Pipeline" -ForegroundColor Cyan
    Write-Host "========================================" -ForegroundColor Cyan
    Write-Host " Branch:          $branchName"
    Write-Host " Current Version: $currentVer"
    Write-Host " Next Version:    $nextVer (tag: $tagName)"
    Write-Host " Platforms:       $($targetPlatforms -join ', ')"
    Write-Host " SkipBuild:       $SkipBuild | SkipSign: $SkipSign | SkipPush: $SkipPush"
    Write-Host ""

    if (-not $SkipPush) {
        $existingTag = git tag -l $tagName
        if ($existingTag) {
            throw "Git tag '$tagName' already exists. Choose a higher version or bump."
        }
        if (-not $AllowDirty) {
            $dirty = git status --porcelain | Where-Object { $_ -notmatch '^\s*M\s+src/Version\.props$' }
            if ($dirty) {
                throw "Working tree has uncommitted changes. Commit/stash them first or pass -AllowDirty.`n$($dirty -join "`n")"
            }
        }
        # Verify gh CLI auth early before spending time building.
        gh auth status | Out-Null
        if ($LASTEXITCODE -ne 0) {
            throw "GitHub CLI (gh) is not authenticated. Run 'gh auth login' first."
        }
    }

    if (-not $SkipSign) {
        $signTool = Find-SignTool
        $cert = Find-SigningCert -PreferredThumbprint $CertThumbprint
        Write-Host "[CERT] Found: $($cert.Subject) | Thumbprint: $($cert.Thumbprint) | Expires: $($cert.NotAfter.ToString('yyyy-MM-dd'))"
        Write-Host "[TOOL] SignTool: $signTool"
    }

    if ($DryRun) {
        Write-Host "`n[DRY-RUN] All preflight checks passed. No files were modified." -ForegroundColor Yellow
        exit 0
    }

    # 1. Update src\Version.props
    Set-PropsVersion -PropsPath $versionPropsPath -NewVersion $nextVer

    # 2. Prepare release artifacts folder
    $releaseOutDir = Join-Path $repoRoot "artifacts\releases\$tagName"
    if (Test-Path $releaseOutDir) {
        Remove-Item -Path $releaseOutDir -Recurse -Force
    }
    New-Item -ItemType Directory -Path $releaseOutDir -Force | Out-Null

    $assets = @()

    # 3. Build, stage, sign, and package each platform (x64, ARM64)
    foreach ($plat in $targetPlatforms) {
        Write-Host "`n----------------------------------------" -ForegroundColor Cyan
        Write-Host " Building & Packaging Platform: $plat" -ForegroundColor Cyan
        Write-Host "----------------------------------------" -ForegroundColor Cyan

        if (-not $SkipBuild) {
            Write-Host "[BUILD] Running $buildScriptPath -Platform $plat -Configuration Release ..." -ForegroundColor Cyan
            & $buildScriptPath -Platform $plat -Configuration Release -Path $repoRoot
            if ($LASTEXITCODE -ne 0) {
                throw "Build failed for $plat with exit code $LASTEXITCODE"
            }
        } else {
            Write-Host "[BUILD] Skipped for $plat (-SkipBuild)." -ForegroundColor Yellow
        }

        $releaseBinDir = Join-Path $repoRoot "artifacts\bin\$plat\Release"
        if (-not (Test-Path (Join-Path $releaseBinDir 'PowerToys.exe'))) {
            throw "PowerToys.exe not found in $releaseBinDir"
        }

        $stagingDir = Join-Path $releaseOutDir "staging-$plat"
        New-Item -ItemType Directory -Path $stagingDir -Force | Out-Null

        Write-Host "[STAGE] Collecting $plat runtime files from $releaseBinDir ..." -ForegroundColor Cyan
        $binaryFiles = @()
        $binaryFiles += Get-ChildItem -Path $releaseBinDir -File -Filter 'PowerToys*.exe'
        $binaryFiles += Get-ChildItem -Path $releaseBinDir -File -Filter 'PowerToys*.dll'

        foreach ($requiredRuntime in @(
            'Microsoft.WindowsAppRuntime.dll',
            'Microsoft.Internal.FrameworkUdk.dll'
        )) {
            $reqPath = Join-Path $releaseBinDir $requiredRuntime
            if (-not (Test-Path $reqPath)) {
                throw "Required Windows App Runtime dependency missing: $reqPath"
            }
            $binaryFiles += Get-Item $reqPath
        }

        foreach ($extraName in @(
            'Microsoft.WindowsAppRuntime.Bootstrap.dll',
            'Microsoft.WindowsAppRuntime.pri',
            'MRM.dll',
            'PushNotificationsLongRunningTask.ProxyStub.dll',
            'SessionHandleIPCProxyStub.dll',
            'RestartAgent.exe',
            'WebView2Loader.dll'
        )) {
            $extraPath = Join-Path $releaseBinDir $extraName
            if (Test-Path $extraPath) {
                $binaryFiles += Get-Item $extraPath
            }
        }

        $msixFiles = @(Get-ChildItem -Path $releaseBinDir -File -Filter '*.msix' -ErrorAction SilentlyContinue)

        foreach ($f in $binaryFiles) {
            Copy-Item -Path $f.FullName -Destination (Join-Path $stagingDir $f.Name) -Force
        }
        foreach ($m in $msixFiles) {
            Copy-Item -Path $m.FullName -Destination (Join-Path $stagingDir $m.Name) -Force
        }

        foreach ($subDir in @('Assets', 'svgs', 'SparsePackages')) {
            $srcSub = Join-Path $releaseBinDir $subDir
            if (Test-Path $srcSub) {
                Copy-Item -Path $srcSub -Destination (Join-Path $stagingDir $subDir) -Recurse -Force
            }
        }

        if (-not $SkipSign) {
            $toSign = @(
                Get-ChildItem -Path $stagingDir -File |
                Where-Object { $_.Name -like 'PowerToys*.exe' -or $_.Name -like 'PowerToys*.dll' } |
                Select-Object -ExpandProperty FullName
            )
            Invoke-SignBinaries -SignToolPath $signTool -Cert $cert -FilePaths $toSign
        }

        # Verify required files are present in staged payload
        foreach ($mustHave in @(
            'PowerToys.exe',
            'PowerToys.Settings.exe',
            'Microsoft.WindowsAppRuntime.dll',
            'Microsoft.Internal.FrameworkUdk.dll',
            'Assets\SettingsUI\i18n\en-US.json',
            'Assets\SettingsUI\i18n\ko-KR.json',
            'Assets\SettingsUI\Fonts\DNFForgedBlade-Light.ttf',
            'Assets\ShortcutGuide\Guides\_windows.json'
        )) {
            if (-not (Test-Path (Join-Path $stagingDir $mustHave))) {
                throw "Staged $plat payload is missing required file: $mustHave"
            }
        }

        $zipName = "TailoredPowerToys-$tagName-$plat.zip"
        $zipPath = Join-Path $releaseOutDir $zipName
        $shaPath = "$zipPath.sha256"

        Write-Host "[PACKAGE] Creating $zipName ..." -ForegroundColor Cyan
        Compress-Archive -Path (Join-Path $stagingDir '*') -DestinationPath $zipPath -CompressionLevel Optimal -Force

        $hash = (Get-FileHash -Path $zipPath -Algorithm SHA256).Hash.ToLowerInvariant()
        Set-Content -Path $shaPath -Value "$hash  $zipName" -Encoding ASCII
        $zipSizeMb = [math]::Round((Get-Item $zipPath).Length / 1MB, 2)
        Write-Host "[PACKAGE] Created $zipPath ($zipSizeMb MB)" -ForegroundColor Green
        Write-Host "[PACKAGE] SHA-256: $hash"

        Remove-Item -Path $stagingDir -Recurse -Force -ErrorAction SilentlyContinue

        # Startup smoke test on host architecture: extract zip into clean temp dir and verify PowerToys.exe stays alive.
        $hostArch = if ($env:PROCESSOR_ARCHITECTURE -eq 'ARM64') { 'ARM64' } else { 'x64' }
        if ($plat -eq $hostArch) {
            $smokeDir = Join-Path $releaseOutDir "smoke-$plat"
            Write-Host "[SMOKE] Verifying $zipName extracts and launches cleanly..." -ForegroundColor Cyan
            Expand-Archive -Path $zipPath -DestinationPath $smokeDir -Force
            $smokeExe = Join-Path $smokeDir 'PowerToys.exe'
            $proc = Start-Process -FilePath $smokeExe -ArgumentList '--dont-elevate' -WorkingDirectory $smokeDir -PassThru
            try {
                Start-Sleep -Seconds 3
                if ($proc.HasExited) {
                    throw "Smoke test FAILED: $smokeExe exited prematurely with code $($proc.ExitCode)"
                }
                Write-Host "[SMOKE] PowerToys.exe ($plat) stayed running cleanly (PID $($proc.Id))." -ForegroundColor Green
            } finally {
                Get-Process -Name 'PowerToys*' -ErrorAction SilentlyContinue | Where-Object {
                    try { $_.MainModule.FileName -like "$smokeDir\*" } catch { $false }
                } | Stop-Process -Force -ErrorAction SilentlyContinue
                Start-Sleep -Milliseconds 400
                Remove-Item -Path $smokeDir -Recurse -Force -ErrorAction SilentlyContinue
            }
        }

        $assets += $zipPath
        $assets += $shaPath
    }

    # 4. Export public certificate (.cer)
    $cerOutPath = Join-Path $releaseOutDir 'TailoredPowerToys-SigningCert.cer'
    if (-not $SkipSign) {
        Export-Certificate -Cert $cert -FilePath $cerOutPath -Type CERT -Force | Out-Null
        Write-Host "`n[CERT] Exported public certificate -> $cerOutPath" -ForegroundColor Green
        $assets += $cerOutPath
    }

    if ($SkipPush) {
        Write-Host "`n[DONE] Local release artifacts ready in: $releaseOutDir" -ForegroundColor Green
        exit 0
    }

    # 5. Git commit, annotated tag, push
    Write-Host "`n[GIT] Committing version bump and tagging $tagName ..." -ForegroundColor Cyan
    git add src/Version.props
    $stagedDiff = git diff --cached --name-only
    if ($stagedDiff) {
        git commit -m "Release $tagName"
        if ($LASTEXITCODE -ne 0) { throw "git commit failed." }
    }

    git tag -a $tagName -m "Tailored PowerToys $tagName"
    if ($LASTEXITCODE -ne 0) { throw "git tag failed." }

    git push origin $branchName
    if ($LASTEXITCODE -ne 0) { throw "git push branch failed." }

    git push origin $tagName
    if ($LASTEXITCODE -ne 0) { throw "git push tag failed." }

    # 6. Publish GitHub Release
    $notes = if ($ReleaseNotes) { $ReleaseNotes } else { Build-AutoReleaseNotes -TargetVersion $nextVer -BuiltPlatforms $targetPlatforms }
    $notesFile = Join-Path $releaseOutDir 'release-notes.md'
    Set-Content -Path $notesFile -Value $notes -Encoding UTF8

    Write-Host "`n[GITHUB] Publishing GitHub Release $tagName ..." -ForegroundColor Cyan
    gh release create $tagName @assets --title "Tailored PowerToys $tagName" --notes-file $notesFile --target $branchName
    if ($LASTEXITCODE -ne 0) {
        throw "gh release create failed with exit code $LASTEXITCODE"
    }

    Write-Host "`n[SUCCESS] Published Tailored PowerToys $tagName ($($targetPlatforms -join ', ')) to GitHub Releases!" -ForegroundColor Green
} finally {
    Pop-Location
}
