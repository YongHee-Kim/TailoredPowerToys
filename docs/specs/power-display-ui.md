# Spec: Native C++ Power Display Flyout UI (`T4.2b`)

## Scope & Constraints
- **Allowed directory:** `src/modules/powerdisplay/PowerDisplay/` only (do NOT touch `Assets/PowerDisplay/PowerDisplay.ico`, only copy it via `CopyFileToFolders`).
- **Do NOT modify:** `PowerToys.slnx`, `TASKBOARD.md`, `docs/`, `src/common/`, `src/runner/`, `PowerDisplayLib/`, `PowerDisplayModuleInterface/`, `PowerDisplay.UnitTests/`.
- **Target OS & Arch:** Windows 11 only (`10.0.22000.0` min, `10.0.26100.0` SDK), `x64` and `ARM64` only. Pure native C++23 (`stdcpplatest`, `/W4 /WX`). Zero C#, zero .NET, zero ATL.
- **UI Library:** Dear ImGui `1.92.7` via vcpkg (`imgui[win32-binding,dx11-binding]`, already installed in `artifacts\vcpkg\x64\x64-windows-static\`).
- **Engine Library:** Links directly against `PowerDisplayLib.vcxproj` (`artifacts\bin\x64\Debug\PowerDisplayLib.lib`).

## Project & GUID
- `src/modules/powerdisplay/PowerDisplay/PowerDisplay.vcxproj`
- GUID: `{aa3b4c5d-6e7f-4809-ab12-cdef01234567}`
- `ConfigurationType`: `Application`, `SubSystem`: `Windows`, `TargetName`: `PowerToys.PowerDisplay`
- `OutDir`: `$(BinRoot)`
- References: `PowerDisplayLib.vcxproj` (`{88192a3b-4c5d-46e7-8901-abcdef012345}`), `logger.vcxproj`, `SettingsAPI.vcxproj`, `Themes.vcxproj`, `Display.vcxproj`, `version.vcxproj`.
- Imports: `deps\spdlog.props`, `packages\Microsoft.Windows.CppWinRT.2.0.250303.1`, `packages\Microsoft.Windows.ImplementationLibrary.1.0.260126.7`.
- Link: `d3d11.lib;dxgi.lib;dxva2.lib;wbemuuid.lib;dwmapi.lib;shcore.lib;shlwapi.lib;shell32.lib;user32.lib;gdi32.lib;ole32.lib;oleaut32.lib;uxtheme.lib;advapi32.lib`.
- Asset: `CopyFileToFolders` `Assets\PowerDisplay\PowerDisplay.ico` → `$(OutDir)\Assets\PowerDisplay\`.

## Runtime Architecture (`PowerToys.PowerDisplay.exe`)

### 1. Lifecycle, Single Instance & IPC
- `DPIAware::EnableDPIAwarenessForThisProcess()` (Per-Monitor V2).
- Single-instance mutex `Local\PowerToys_PowerDisplay_InstanceMutex` (exit `0` cleanly if already running).
- CLI parsing:
  - **Hosted mode (`<runner_pid> <pipe_name>`):**
    - Start hidden (tray icon active if `show_system_tray_icon`).
    - Monitor parent Runner process (`SYNCHRONIZE`) and exit cleanly if Runner exits.
    - Connect to `\\.\pipe\<pipe_name>` with retry (up to 5s) reading UTF-16LE `\r\n`-delimited commands:
      - `Toggle` → toggle flyout visibility
      - `ApplyProfile <name>` → apply matching profile on hardware worker thread
      - `TerminateApp` → post `WM_CLOSE` to cleanly shut down
  - **Standalone mode (no args):** show flyout immediately on launch!
- Also monitor named events on background wait thread:
  - `CommonSharedConstants::TOGGLE_POWER_DISPLAY_EVENT` → toggle flyout
  - `CommonSharedConstants::TERMINATE_POWER_DISPLAY_EVENT` → clean exit
  - `CommonSharedConstants::REFRESH_POWER_DISPLAY_MONITORS_EVENT` / `RESCAN_POWER_DISPLAY_MONITORS_EVENT` → queue monitor rescan
- `WM_DISPLAYCHANGE`: debounced monitor rescan after `settings.monitorRefreshDelay` seconds (clamped `[1, 30]`).
- `FileWatcher` on `%LOCALAPPDATA%\Microsoft\PowerToys\PowerDisplay\settings.json` and `profiles.json` with 500 ms self-write suppression and debounced UI reload.

### 2. Async Hardware Worker Thread
- ALL DDC/CI and WMI operations (`DiscoverMonitors`, `SetBrightness`, `SetContrast`, `SetVolume`, `SetVcpRaw`, `ApplyProfile`) run on a dedicated background worker thread — NEVER on the UI thread!
- Coalesce pending slider writes per `(monitorId, vcpCode)` key so fast dragging produces silky 60 FPS UI and sends only the latest value without flooding DDC/CI.
- If `restoreSettingsOnStartup` is true and a last-known profile/state exists, apply gently after initial discovery.

### 3. System Tray Icon & Identify-Monitors Overlays
- Tray icon loaded from `Assets\PowerDisplay\PowerDisplay.ico` (shown when `show_system_tray_icon == true`, handles `TaskbarCreated`).
- Left-click toggles flyout anchored above taskbar near bottom-right of the cursor's monitor work area.
- Right-click context menu:
  - `Show Power Display`
  - `Refresh Monitors`
  - `Profiles` submenu (lists saved profiles; clicking applies)
  - `Identify Monitors`
  - `Edit settings.json`
  - Separator
  - `Exit`
- **Identify Monitors:** creates brief 2.5s topmost click-through (`WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE`) Win32 badge windows showing large `#1`, `#2`, ... centered on each monitor!

### 4. Dear ImGui Flyout UI (`io.IniFilename = nullptr`, `io.LogFilename = nullptr`)
- Windows 11 rounded corners (`DWMWA_WINDOW_CORNER_PREFERENCE = DWMWCP_ROUND`) and dark/light titlebar/theme synced with `WindowsColors::is_dark_mode()` + `WM_SETTINGCHANGE`.
- `C:\Windows\Fonts\segoeui.ttf` scaled to DPI (ImGui default fallback), low-CPU idle loop (`MsgWaitForMultipleObjects`), `Present(1, 0)` VSync.
- In hosted mode, hides on `Esc` or `WM_ACTIVATE(WA_INACTIVE)`. In standalone mode, `Esc` or window close exits cleanly.
- **Header bar:** `"Power Display"` + **Link** checkbox (when 2+ controllable monitors) + **Refresh** button + **Identify** button (when `show_identify_monitors_button`) + **JSON** button (opens `PowerDisplay\settings.json`).
- **Profile bar** (when `show_profile_switcher` is true): saved profiles dropdown + **Apply** button + **Save Current** button (small inline text input to save a new profile to `profiles.json`).
- **Per-monitor cards:**
  - Friendly name + `#N` badge + `DDC/CI` or `WMI` pill.
  - **Brightness** slider (`0–100%`, mouse-wheel step = `mouse_wheel_increment`; if Linked active and monitor not excluded, propagates via `PlanLinkedBrightness`).
  - Optional controls when supported by monitor: **Contrast** (`0x12`), **Volume** (`0x62`), **Color Preset** combo (`0x14`). **Input Source** (`0x60`) and **Power Mode** (`0xD6`) are intentionally not exposed.
- **Empty / discovering state:** shows `"Scanning monitors..."` during discovery, or detected monitor list + `"No DDC/CI or WMI brightness controls detected"` + **Refresh** + **Max Compatibility Mode** toggle if 0 controllable monitors found.

## Verification (Worker)
Compile ONLY `PowerDisplay.vcxproj` (do NOT rebuild `PowerDisplayLib.vcxproj` or `src/common/`):
```powershell
. .\tools\build\build-common.ps1; Ensure-VsDevEnvironment | Out-Null
msbuild.exe src\modules\powerdisplay\PowerDisplay\PowerDisplay.vcxproj /p:Platform=x64 /p:Configuration=Debug /p:BuildProjectReferences=false /p:SkipLongPathsCheck=true '/p:SolutionDir=E:\Depot\TailoredPowerToys\' /m:1 /nr:false /nologo '/clp:Summary;ErrorsOnly;WarningsOnly'
```
Verify `artifacts\bin\x64\Debug\PowerToys.PowerDisplay.exe` and `artifacts\bin\x64\Debug\Assets\PowerDisplay\PowerDisplay.ico` exist. Report exact created files, build result (0 errors/0 warnings), output sizes, and project GUID.
