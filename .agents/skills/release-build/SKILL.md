---
name: release-build
description: Build, code-sign, version, tag, and publish a Tailored PowerToys release (x64 + ARM64) to GitHub Releases using semantic versioning (1.0.0). Use when the user asks to cut a release, publish a build, bump the version, tag and push a release, or distribute an update to another PC via GitHub Releases.
---

# Release Build — Tailored PowerToys

Automates semantic versioning, Release compilation for **both `x64` and `ARM64`**, Authenticode code signing with this PC's certificate, portable packaging with SHA-256 verification, git tagging/pushing, and publishing to GitHub Releases (`YongHee-Kim/TailoredPowerToys`).

## Semantic Versioning Policy

Format: `MAJOR.MINOR.PATCH` (starting at `1.0.0`, stored in `src/Version.props`):

| Bump | Flag | When to use |
|------|------|-------------|
| **Major** (`X.0.0`) | `-Bump major` (or `-Version X.0.0`) | **Only** when the user explicitly requests a major version bump. |
| **Minor** (`1.Y.0`) | `-Bump minor` | When a **new PowerToys module** is added. |
| **Patch** (`1.0.Z`) | `-Bump patch` *(default)* | All other changes (bug fixes, UI polish, performance, refactors, updater fixes). |

> If `src/Version.props` is currently pre-`1.0.0` (e.g., `0.0.1`), the first release automatically starts at **`1.0.0`**.

## Prerequisites

- Visual Studio 2022/2026 with **x64 and ARM64** C++ build tools + Windows 10/11 SDK (`signtool.exe`)
- Code-signing certificate (`CN=PowerToys Dev, O=PowerToys, L=Redmond, S=Washington, C=US`) with private key installed in `Cert:\CurrentUser\My` (or `Cert:\LocalMachine\My`)
- GitHub CLI (`gh`) authenticated with `repo` scope (`gh auth status`)
- Clean git working tree (commit all release changes before running)
- PowerToys closed on this PC (see step 3)

## Step-by-Step Workflow

1. **Determine the SemVer bump** based on the user's request and changes since the last `v*` tag:
   - Check recent commits: `git log $(git tag -l 'v*' --sort=-v:refname | Select-Object -First 1)..HEAD --oneline` (or `git log -n 15 --oneline` if no tags exist yet).
   - Pick `major` (only if user requested), `minor` (if a new module was added), or `patch` (everything else).
2. **Verify working tree and preflight with `-DryRun`**:
   ```powershell
   .\tools\build\publish-release.ps1 -Bump patch -DryRun
   ```
   Confirm the current version, computed next version, target platforms (`x64, ARM64`), git cleanliness, `gh auth`, `signtool.exe`, and signing certificate.
3. **Ask the user to close PowerToys if it is running.** A running copy locks the Release binaries, so the build fails. Any copy, including Microsoft PowerToys, also makes the launch test fail. Check:
   ```powershell
   Get-Process PowerToys* -ErrorAction SilentlyContinue | Select-Object Id, Name, Path
   ```
   If anything is listed, stop and ask the user to exit PowerToys from its tray icon. Say that Mouse Without Borders and all shortcuts stop working until they start it again after the release. Don't close or kill it yourself. When the user says it is closed, run the check again, and continue only when it lists nothing.
   File Explorer keeps `PowerToys.ImageResizerExt.dll` and `PowerToys.PowerRenameExt.dll` loaded even after PowerToys exits. Once PowerToys is closed, move them aside so the linker can write new ones. Windows allows this for loaded files, and Explorer doesn't need a restart:
   ```powershell
   $old = New-Item -ItemType Directory "artifacts\locked\$(Get-Date -Format yyyyMMdd-HHmmss)"
   Move-Item artifacts\bin\x64\Release\PowerToys.ImageResizerExt.dll, artifacts\bin\x64\Release\PowerToys.PowerRenameExt.dll $old
   ```
4. **Run the full release pipeline** (builds both `x64` and `ARM64` by default):
   ```powershell
   .\tools\build\publish-release.ps1 -Bump <patch|minor|major>
   ```
   Optional flags:
   - `-Version 1.0.0` — explicit SemVer override
   - `-Platforms x64,ARM64` — override target architectures (default: `x64`, `ARM64`)
   - `-ReleaseNotes "..."` — custom markdown release notes (otherwise auto-generated from git log)
   - `-SkipPush` — build, sign, and package into `artifacts\releases\v<Version>\` without pushing or creating a GitHub Release
   - `-SkipBuild` — reuse already-built `artifacts\bin\x64\Release` and `artifacts\bin\ARM64\Release` binaries
   - `-AllowDirty` — allow uncommitted changes in the working tree
5. **Verify the published GitHub Release**:
   ```powershell
   gh release view v<Version> --json tagName,url,assets
   ```
   Confirm all assets are attached:
   - `TailoredPowerToys-v<Version>-x64.zip`
   - `TailoredPowerToys-v<Version>-x64.zip.sha256`
   - `TailoredPowerToys-v<Version>-ARM64.zip`
   - `TailoredPowerToys-v<Version>-ARM64.zip.sha256`
   - `TailoredPowerToys-SigningCert.cer`

   Then tell the user they can start PowerToys again.

## Target PC Certificate & Updating

- Install `TailoredPowerToys-SigningCert.cer` manually on target PCs (Trusted Root Certification Authorities / Trusted People).
- From **Main Menu Bar > About > Update** in Tailored PowerToys Settings, the updater automatically detects the host hardware architecture (`x64` vs `ARM64`) via `IsWow64Process2` and downloads the matching signed package.

## Troubleshooting

| Issue | Resolution |
|-------|------------|
| `Working tree has uncommitted changes` | Commit/stash pending changes first, or pass `-AllowDirty` if intentional. |
| `No valid code-signing certificate` | Check `Get-ChildItem Cert:\CurrentUser\My -CodeSigningCert` or pass `-CertThumbprint <thumbprint>`. |
| `Git tag 'vX.Y.Z' already exists` | Bump to the next version or delete the local tag if it was never pushed. |
| `signtool.exe` timestamp error | The script automatically retries without `/tr` if DigiCert timestamping is unreachable. |
| `LNK1104` or "file in use" during the build | PowerToys is still running, or File Explorer has a context-menu DLL loaded. See step 3, then run again. |
| Build failure | Inspect `artifacts\logs\PowerToys\build.Release.<platform>.errors.log`. |
