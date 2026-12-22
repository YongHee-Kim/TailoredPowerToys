# Spec: Runner ↔ ImGui Settings GUI Integration (`TS.2`)

## Scope & Constraints
- **Allowed directory:** `src/runner/` only.
- **Do NOT modify:** `PowerToys.slnx`, `TASKBOARD.md`, `docs/`, `vcpkg.json`, `src/settings-ui/`, `src/common/`, or any module directory.
- **Target OS & Arch:** Windows 11 `x64` and `ARM64` only.

## Requirements

### 1. Command IDs & Tray Menu (`resource.base.h`, `runner.base.rc`, `Resources.resx`, `tray_icon.cpp`)
- **KEEP EXISTING IDs EXACT** (ImGui Settings GUI posts these directly to `PToyTrayIconWindow`):
  - `ID_CLOSE_MENU_COMMAND = 40001`
  - `ID_SETTINGS_MENU_COMMAND = 40002`
  - `ID_ABOUT_MENU_COMMAND = 40003`
  - `ID_RELOAD_SETTINGS_COMMAND = 40008`
- Add `ID_EDIT_SETTINGS_JSON_COMMAND = 40009` to `src/runner/resource.base.h`.
- Update `ID_TRAY_MENU` in `src/runner/runner.base.rc` (remember `runner.vcxproj` runs `convert-resx-to-rc.ps1` using `Resources.resx` — add matching `<data name="SETTINGS_GUI_MENU_TEXT">` in `src/runner/Resources.resx`!):
  - `Settings` (`ID_SETTINGS_MENU_COMMAND`)
  - `Edit settings.json` (`ID_EDIT_SETTINGS_JSON_COMMAND`)
  - `Reload settings` (`ID_RELOAD_SETTINGS_COMMAND`)
  - `About` (`ID_ABOUT_MENU_COMMAND`)
  - Separator
  - `Close` (`ID_CLOSE_MENU_COMMAND`)
- Update `src/runner/tray_icon.cpp`:
  - `ID_SETTINGS_MENU_COMMAND` (and tray icon left-click / double-click) calls `open_settings_window(std::nullopt)` (opens/focuses `PowerToys.Settings.exe`).
  - `ID_EDIT_SETTINGS_JSON_COMMAND` calls `open_settings_json_file()`.
  - Keep `ID_RELOAD_SETTINGS_COMMAND`, `ID_ABOUT_MENU_COMMAND`, `ID_CLOSE_MENU_COMMAND` working cleanly.
  - Refresh menu labels cleanly from `GET_RESOURCE_STRING(...)` (`IDS_SETTINGS_GUI_MENU_TEXT`, `IDS_EDIT_SETTINGS_JSON_MENU_TEXT`, `IDS_RELOAD_SETTINGS_MENU_TEXT`, `IDS_ABOUT_MENU_TEXT`, `IDS_CLOSE_MENU_TEXT`).

### 2. Settings Window Launcher (`settings_window.h`, `settings_window.cpp`)
- Declare `void open_settings_json_file();` in `src/runner/settings_window.h`.
- Move the existing ensure-default + `ShellExecuteW` open logic on `settings.json` into `open_settings_json_file()`.
- Update `open_settings_window(std::optional<std::wstring> settings_window)`:
  1. Respect `settings_window_startup.DeferOrCancel(settings_window)`.
  2. Ensure `settings.json` exists on disk (creating defaults if missing, with self-write suppression).
  3. Check if an existing `PowerToys_ImGui_SettingsWindow` window is open via `FindWindowW(L"PowerToys_ImGui_SettingsWindow", nullptr)`. If found: `ShowWindow(existing, SW_RESTORE)` if minimized (`IsIconic`), `SetForegroundWindow(existing)`, and return.
  4. Resolve `const std::wstring exePath = get_module_folderpath() + L"\\PowerToys.Settings.exe";`.
  5. If `exePath` exists:
     - Reset `g_terminateSettingsEvent` (if valid).
     - Launch `PowerToys.Settings.exe --pid <GetCurrentProcessId()>` via `CreateProcessW` (`bInheritHandles = FALSE`).
     - Store `g_settings_process_id = pi.dwProcessId`, close `pi.hThread` and `pi.hProcess`.
     - If `CreateProcessW` fails, log error and fall back to `open_settings_json_file()`.
  6. If `exePath` does not exist, fall back cleanly to `open_settings_json_file()`.
- Update `close_settings_window()`:
  - If `g_settings_process_id != 0`, signal `g_terminateSettingsEvent`, open process (`SYNCHRONIZE | PROCESS_TERMINATE`), wait up to 1500 ms for clean exit, fall back to `TerminateProcess` only if still running, reset `g_settings_process_id = 0` and `ResetEvent(g_terminateSettingsEvent)`.
  - Also verify no handle leak if `g_terminateSettingsEvent` is signaled when Settings was already closed.

## Verification (Worker)
Compile ONLY your 2 assigned `.vcxproj` files:
```powershell
. .\tools\build\build-common.ps1; Ensure-VsDevEnvironment | Out-Null
msbuild.exe src\runner\runner.vcxproj /p:Platform=x64 /p:Configuration=Debug /p:BuildProjectReferences=false /p:SkipLongPathsCheck=true '/p:SolutionDir=E:\Depot\TailoredPowerToys\' /m /nologo '/clp:Summary;ErrorsOnly;WarningsOnly'
msbuild.exe src\runner\UnitTests\UnitTests-Runner.vcxproj /p:Platform=x64 /p:Configuration=Debug /p:BuildProjectReferences=false /p:SkipLongPathsCheck=true '/p:SolutionDir=E:\Depot\TailoredPowerToys\' /m /nologo '/clp:Summary;ErrorsOnly;WarningsOnly'
```
Run `vstest.console.exe` on `artifacts\bin\x64\Debug\tests\Runner\Runner.UnitTests.dll` and confirm no regressions (`61/63` pass; 2 pre-existing `SettingsCliTests` ACL failures).
Report exact modified files, build results (0 errors/0 warnings), and test counts.
