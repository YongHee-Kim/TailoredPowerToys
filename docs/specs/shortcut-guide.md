# Spec: Restore & Adapt Native C++ Shortcut Guide V1 (`T1.2`)

## Scope
**Allowed files to modify:** `src/modules/ShortcutGuide/` only.
**Do NOT modify:** `PowerToys.slnx`, `TASKBOARD.md`, `src/common/`, `src/runner/`, or git branches/history.

## Context
The native C++/Direct2D Shortcut Guide V1 sources have already been restored into `src/modules/ShortcutGuide/`:
- `src/modules/ShortcutGuide/ShortcutGuide/ShortcutGuide.vcxproj` (ProjectGuid `{2edb3eb4-fa92-4bff-b2d8-566584837231}`, outputs `PowerToys.ShortcutGuide.exe` + `Assets\ShortcutGuide\*.svg` into `$(OutDir)`)
- `src/modules/ShortcutGuide/ShortcutGuideModuleInterface/ShortcutGuideModuleInterface.vcxproj` (ProjectGuid `{2d604c07-51fc-46bb-9eb7-75aecc7f5e81}`, outputs `PowerToys.ShortcutGuideModuleInterface.dll` into `$(OutDir)`)
- Both use `packages.config` referencing `Microsoft.Windows.CppWinRT` `2.0.250303.1` (already present in `packages/`).

## Requirements

### 1. Adapt MSBuild & Code to Current `tailored` Toolchain / Common Libs
- Verify both `.vcxproj` files import cleanly with root `Directory.Build.props`, `Cpp.Build.props`, `Directory.Build.targets`, and `deps\spdlog.props`.
- Fix any compiler warnings/errors under `/W4 /WX /std:c++latest` (MSVC v145 / VS 2026) and any API drift in `src/common/` headers (`SettingsAPI`, `logger`, `Display`, `Themes`, `Telemetry/EtwTrace`, `utils`, `interop/shared_constants.h`, `hooks/LowlevelKeyboardEvent.h`).
- Confirm `ShortcutGuide.vcxproj` copies all `Assets\ShortcutGuide\*.svg` files to `$(OutDir)\Assets\ShortcutGuide\`.
- Confirm both binaries output directly to `$(RepoRoot)$(Platform)\$(Configuration)\` as:
  - `PowerToys.ShortcutGuideModuleInterface.dll` (matching Runner's `knownModules[]` entry)
  - `PowerToys.ShortcutGuide.exe`
- Confirm `generateResourceFiles` invokes `convert-resx-to-rc.ps1` cleanly with both `ShortcutGuide` and `ShortcutGuideModuleInterface`.

### 2. Direct JSON Configuration Readiness
- Verify how `ShortcutGuideModuleInterface/dllmain.cpp` and `ShortcutGuide/` load `%LOCALAPPDATA%\Microsoft\PowerToys\Shortcut Guide\settings.json`:
  - Must gracefully fall back to valid defaults when `settings.json` does not exist yet or is missing optional keys (default hotkey `Shift+Win+/`, overlay opacity `90`, theme `system`, `use_legacy_press_win_key_behavior=false`, press times `900`).
  - Ensure `ShortcutGuide` does not crash if fields are absent or malformed when a user edits `settings.json` directly.
  - Check whether `ShortcutGuide/shortcut_guide.cpp` or `overlay_window.cpp` reads `settings.json` cleanly when launched, and document the exact `settings.json` schema in your report so we can keep it consistent with our JSON-only setup.

### 3. Build Verification
- Do NOT rebuild `src/common/*.vcxproj` (they are shared with the sibling Runner worker). Compile ONLY your assigned `.vcxproj` files:
  - `msbuild.exe src\modules\ShortcutGuide\ShortcutGuide\ShortcutGuide.vcxproj /p:Platform=x64 /p:Configuration=Debug /p:BuildProjectReferences=false /p:SkipLongPathsCheck=true /m`
  - `msbuild.exe src\modules\ShortcutGuide\ShortcutGuideModuleInterface\ShortcutGuideModuleInterface.vcxproj /p:Platform=x64 /p:Configuration=Debug /p:BuildProjectReferences=false /p:SkipLongPathsCheck=true /m`
- Verify both succeed with **0 errors**.

## Acceptance Criteria
1. Only files under `src/modules/ShortcutGuide/` are modified.
2. Zero `.cs` / `.csproj` files exist inside `src/modules/ShortcutGuide/`.
3. Both `ShortcutGuide.vcxproj` and `ShortcutGuideModuleInterface.vcxproj` build with 0 errors and output `PowerToys.ShortcutGuide.exe`, `Assets\ShortcutGuide\*.svg`, and `PowerToys.ShortcutGuideModuleInterface.dll` into `x64\Debug\`.
4. Report exact modified files, any API adaptations made, the exact `settings.json` schema, and the two project GUIDs + build dependency recommendation for `PowerToys.slnx`.
