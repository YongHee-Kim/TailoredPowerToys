# Spec: Runner Minimalization & JSON-Only Settings UX (`T1.1`)

> **Historical (Phase 1).** The runner now loads 14 modules, and `Mouse Without Borders`, `ZoomIt` and `Window Hopper` are off by default (`knownModules[]` in `src/runner/main.cpp`). The tray menu and settings launch changed in [runner-settings-integration.md](runner-settings-integration.md).

## Scope
**Allowed files to modify:** `src/runner/` only (including `src/runner/UnitTests/`).
**Do NOT modify:** `PowerToys.slnx`, `TASKBOARD.md`, `src/common/`, `src/modules/`, or git branches/history.

## Requirements

### 1. Trim `knownModules[]` to the 8 Kept Modules (All `DefaultEnabled::Yes`)
In `src/runner/main.cpp`, replace the contents of `knownModules[]` with **only** these 8 entries, all using `DefaultEnabled::Yes`:
```cpp
{ L"AlwaysOnTop", L"PowerToys.AlwaysOnTopModuleInterface.dll", DefaultEnabled::Yes, powertoys_gpo::getConfiguredAlwaysOnTopEnabledValue },
{ L"GrabAndMove", L"PowerToys.GrabAndMoveModuleInterface.dll", DefaultEnabled::Yes, powertoys_gpo::getConfiguredGrabAndMoveEnabledValue },
{ L"Shortcut Guide", L"PowerToys.ShortcutGuideModuleInterface.dll", DefaultEnabled::Yes, powertoys_gpo::getConfiguredShortcutGuideEnabledValue },
{ L"Awake", L"PowerToys.AwakeModuleInterface.dll", DefaultEnabled::Yes, powertoys_gpo::getConfiguredAwakeEnabledValue },
{ L"ColorPicker", L"PowerToys.ColorPicker.dll", DefaultEnabled::Yes, powertoys_gpo::getConfiguredColorPickerEnabledValue },
{ L"File Explorer", L"PowerToys.powerpreview.dll", DefaultEnabled::Yes },
{ L"PowerDisplay", L"PowerToys.PowerDisplayModuleInterface.dll", DefaultEnabled::Yes, powertoys_gpo::getConfiguredPowerDisplayEnabledValue },
{ L"MouseWithoutBorders", L"PowerToys.MouseWithoutBordersModuleInterface.dll", DefaultEnabled::Yes, powertoys_gpo::getConfiguredMouseWithoutBordersEnabledValue },
```
Note: `Shortcut Guide` loads `PowerToys.ShortcutGuideModuleInterface.dll` directly from `$(OutDir)` (no `WinUI3Apps\` prefix) because we restored the pure C++ V1 module.

### 2. Skip Unbuilt Module DLLs Gracefully (No Popup)
In `src/runner/powertoy_module.cpp`, update `is_left_out_of_build(std::wstring_view dllPath)` so that in this tailored build, any missing module DLL (`!std::filesystem::exists(dllPath, error)`) is treated as left out of the build — logged via `Logger::info(...)` and skipped without a `MessageBoxW` popup (no dependency on `PowerToys.FeatureSelection.txt`).
Update `src/runner/UnitTests/ModuleLoadingTests.cpp` accordingly (test that a missing DLL returns `true` and an existing DLL like `testModulePath` returns `false`, and verify `known_modules()` behavior where appropriate).
Note: `ModuleLoadingTests.cpp` provides a link-time seam override for `known_modules()` — keep that seam intact.

### 3. Remove Dead C# App Launches
- `src/runner/main.cpp`: Remove/disable `DetectAiCapabilitiesAsync()` (ImageResizer AI detection) and `QuickAccessHost::start()` / `QuickAccessHost::stop()`.
- `src/runner/general_settings.cpp`: Remove `DetectAiCapabilitiesAsync(true)` and `QuickAccessHost::start()` / `QuickAccessHost::stop()` calls. (Keep `apply_general_settings` clean without dead ImageResizer branches.)
- `src/runner/settings_window.cpp`:
  - Replace `open_settings_window(std::optional<std::wstring>)` so it:
    1. Resolves `const auto path = PTSettingsHelper::get_powertoys_general_save_file_location();`.
    2. If the file does not exist yet, ensures the parent directory exists and saves the current `get_general_settings().to_json()` via `PTSettingsHelper::save_general_settings(...)` (marked as a self-write so the watcher ignores it).
    3. Opens `path` with `ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL)`.
  - Make `open_oobe_window()` return `false` without launching any process.
  - Make `open_scoobe_window()` a no-op.
  - Keep `complete_settings_window_startup`, `cancel_settings_window_startup`, `close_settings_window`, `start_settings_cli_server`, `stop_settings_cli_server`, and `ESettingsWindowNames` conversions compiling cleanly for existing callers/tests (avoid breaking `SettingsWindowStartupTests.cpp` or `SettingsCliTests.cpp`).

### 4. JSON-Only Tray Menu (`src/runner/tray_icon.cpp`, `resource.base.h`, `runner.base.rc`, `Resources.resx`)
Note: `runner.vcxproj` runs `tools\build\convert-resx-to-rc.ps1` to generate `Generated Files\resource.h` and `Generated Files\runner.rc` from `resource.base.h`, `runner.base.rc`, and `Resources.resx`.
Any new menu string ID added to `resource.base.h` / `runner.base.rc` must have a matching `<data name="...">` entry in `Resources.resx`.
Update the tray menu to contain:
- **Edit settings.json** (`ID_SETTINGS_MENU_COMMAND`) — opens `settings.json` via `open_settings_window(std::nullopt)`
- **Reload settings** (`ID_RELOAD_SETTINGS_COMMAND`, e.g., `40008`, with `RELOAD_SETTINGS_MENU_TEXT` in `Resources.resx`) — calls `reload_general_settings_from_disk()` on the main UI thread
- **About** (`ID_ABOUT_MENU_COMMAND`)
- Separator
- **Close** (`ID_CLOSE_MENU_COMMAND`)
Remove dead Quick Access, Documentation, Report Bug, and Update Available menu entries from the tray menu (keep helper symbols only if referenced elsewhere in `src/runner/`).
Left-click and double-click on the tray icon should open `settings.json` directly (`open_settings_window(std::nullopt)`).

### 5. Debounced `FileWatcher` Hot-Reload of `settings.json`
In `src/runner/general_settings.h` and `src/runner/general_settings.cpp` (wired in `src/runner/main.cpp`):
- Add `void reload_general_settings_from_disk();` (main thread only):
  - Re-reads `settings.json` via `load_general_settings_checked()`. If missing or transient read error, logs warning and returns without overwriting the file.
  - Updates cached general settings globals and applies tray icon visibility & theme-adaptive tray icon state (do NOT call `QuickAccessHost`).
  - Reconciles every entry in `known_modules()` against the `enabled` map (respecting GPO and `defaultEnabled` when a key is absent):
    - If target is `true` and module is not loaded: load via `load_known_module(name)` (missing DLLs are silently skipped).
    - If loaded and `powertoy->is_enabled() != target_enabled`: call `enable()` or `disable()`, update `HotkeyConflictManager`, and call `powertoy.UpdateHotkeyEx()`.
  - Does **NOT** overwrite `settings.json` during reload.
- Add `start_general_settings_watcher()` / `stop_general_settings_watcher()` using `<common/SettingsAPI/FileWatcher.h>` watching `PTSettingsHelper::get_powertoys_general_save_file_location()`.
  - Guard against self-write reload loops using an atomic timestamp (`std::atomic<ULONGLONG>` last self-write `GetTickCount64()`; ignore watcher callbacks within e.g. 500 ms of a Runner write).
  - Dispatch `reload_general_settings_from_disk()` onto the main UI thread via `dispatch_run_on_main_ui_thread(...)` with a small debounce (or guard against duplicate queued reloads via an `std::atomic_bool reloadPending`).
  - Start the watcher in `runner()` after `start_enabled_powertoys()` and stop it cleanly before shutdown.
- Mark self-writes wherever Runner itself calls `PTSettingsHelper::save_general_settings(...)` in `src/runner/`.

### 6. Build & Unit Tests Verification
- Compile ONLY your assigned projects (do NOT rebuild project references):
  - `msbuild.exe src\runner\runner.vcxproj /p:Platform=x64 /p:Configuration=Debug /p:BuildProjectReferences=false /p:SkipLongPathsCheck=true /m`
  - `msbuild.exe src\runner\UnitTests\UnitTests-Runner.vcxproj /p:Platform=x64 /p:Configuration=Debug /p:BuildProjectReferences=false /p:SkipLongPathsCheck=true /m`
  - (Also check `tools\build\build.ps1` / VS DevShell initialization.)
- Update `src/runner/UnitTests/ModuleLoadingTests.cpp` for the new `is_left_out_of_build` semantics and confirm no test breaks.
- Run `vstest.console.exe` against `artifacts\bin\x64\Debug\tests\Runner\Runner.UnitTests.dll` (note: project `OutputName` is `Runner.UnitTests.dll` or `UnitTests-Runner.dll` — check `artifacts\bin\x64\Debug\tests\Runner\`). Report exact pass/fail counts, noting the 2 pre-existing `SettingsCliTests.cpp` failures if they still reproduce.

## Acceptance Criteria
1. Only files under `src/runner/` are modified.
2. Both `runner.vcxproj` and `UnitTests-Runner.vcxproj` build with 0 errors.
3. `knownModules[]` has exactly the 8 modules above, all `DefaultEnabled::Yes`.
4. No dead ImageResizer / QuickAccess / Settings.exe / OOBE / SCOOBE process launches remain.
5. Tray icon offers Edit settings.json, Reload settings, About, Close; clicking opens `settings.json`.
6. Debounced `FileWatcher` hot-reloads `settings.json` on the main UI thread with self-write suppression.
7. Report exact modified files, build results, and test results.
