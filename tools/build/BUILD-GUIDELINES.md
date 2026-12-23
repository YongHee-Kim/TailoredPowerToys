# Build scripts – quick guideline

Use these scripts to build PowerToys locally. They auto-detect your platform (x64/arm64), initialize the Visual Studio developer environment, and write helpful logs on failure.

## Quick start

- Everything, from the repo root: `tools\build\build.cmd`
- Only the projects in the current folder: run the same script from that folder

The first build also restores the NuGet and vcpkg packages, so it takes longer. All output goes to `artifacts\`; the programs are in `artifacts\bin\<platform>\<configuration>`.

## Scripts

| Script | Use |
| --- | --- |
| `build.ps1`, `build.cmd` | Builds the solution or the projects in the current folder, or in `-Path` |
| `build-arm64.ps1` | Builds everything for ARM64. `-Pull` updates the branch first, `-Clean` removes the old output |
| `clean-artifacts.ps1` | Removes build output after a broken build |
| `publish-release.ps1` | Builds, signs and publishes a release. Follow the [release-build skill](../../.agents/skills/release-build/SKILL.md) |
| `build-common.ps1`, `convert-resx-to-rc.ps1` | Used by the other scripts and the projects |
| `build-essentials.ps1`, `setup-dev-environment.ps1` | From upstream, not adapted to this fork. `build-essentials.ps1` fails: it builds a C# settings project that no longer exists |

`build.ps1` options:

- `-Platform x64|arm64` (default: this PC) and `-Configuration Debug|Release` (default: `Debug`)
- `-RestoreOnly` restores packages without building
- Other arguments go to MSBuild: `./tools/build/build.ps1 '/p:SomeProp=Value'`
- For a single `.vcxproj` it sets `/p:SolutionDir=` to the repo root, so the output folders match a full build. Pass your own `/p:SolutionDir=` to change that.

## Logs and troubleshooting
- On failure, see logs in `artifacts\logs\<project>\` at the root of the repo/worktree that contains the project being built (the first parent folder with `PowerToys.slnx`, even when the `tools\build` scripts come from another clone on PATH), where `<project>` is the solution/project file name without its extension:
  - `build.<configuration>.<platform>.all.log` — full text log
  - `build.<configuration>.<platform>.errors.log` — errors only
  - `build.<configuration>.<platform>.warnings.log` — warnings only
  - `build.<configuration>.<platform>.trace.binlog` — open with MSBuild Structured Log Viewer
- VS environment init:
  - Scripts try DevShell first (`Microsoft.VisualStudio.DevShell.dll` / `Enter-VsDevShell`), then fall back to `VsDevCmd.bat`.
  - If VS isn't found, run from "Developer PowerShell for VS 2022" or "Developer PowerShell for VS", or ensure `vswhere.exe` exists under `Program Files (x86)\Microsoft Visual Studio\Installer`.

## Notes
- Override platform explicitly with `-Platform x64|arm64` if needed.
- `build.cmd` forwards all arguments to `build.ps1`.
