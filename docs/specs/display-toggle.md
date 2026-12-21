# Worker Spec: Native C++ Display Toggle Module (`T12.2a` & `T12.2b`)

## 1. Objective & Scope
Port the owner's MIT-licensed Rust utility **`YongHee-Kim/DisplayToggle`** to pure native C++23 inside `src/modules/DisplayToggle/`, integrated with the shared synthesized sound engine (`src/common/Sound/`).

- **Module identity (Settings GUI v2 contract):**
  - `enabled` key: **`DisplayToggle`**
  - Module DLL: **`PowerToys.DisplayToggleModuleInterface.dll`**
  - Executable: **`PowerToys.DisplayToggle.exe`**
  - Default enabled: **`true`** (`DefaultEnabled::Yes`)
  - Settings file: **`%LOCALAPPDATA%\Microsoft\PowerToys\DisplayToggle\settings.json`**
  - Properties:
    - `toggle_mode`: `int` (`1`..`3`, default `1`: `1` = PC Screen ⇄ Second Screen, `2` = PC Screen ⇄ Extend, `3` = PC Screen ⇄ Duplicate)
    - `play_sound`: `bool` (default `true`)
    - `activation_shortcut`: `HotkeyObject` (default **`Win+Ctrl+Shift+D`**, VK `0x44`, zero conflict with Windows `Win+P` or existing modules)
- **Platform policy:** Windows 11 only (`10.0.22000.0` min, `10.0.26100.0` SDK), `x64` and `ARM64` only (NO `Win32` configs), C++23, `/W4 /WX`, **zero ATL**, **zero C#/.NET**, **ARM64-clean**.
- **Forbidden:** Do NOT edit `PowerToys.slnx`, `TASKBOARD.md`, `src/runner/`, `src/settings-ui/`, or `src/common/Sound/`. Do NOT inspect `main` or git history.

---

## 2. Sub-task `T12.2a`: Pure Core Library, Unit Tests & ATL-free Module Interface
**Allowed edits:** `src/modules/DisplayToggle/{DisplayToggleLib,DisplayToggle.UnitTests,DisplayToggleModuleInterface}/**`.

### 2.1 `DisplayToggleLib` (StaticLibrary, ZERO `Sound.lib` dependency)
- `DisplayToggleLib.vcxproj`:
  - `OutDir = $(RepoRoot)$(Platform)\$(Configuration)\`, `IntDir = $(Platform)\$(Configuration)\DisplayToggleLib\`, `TargetName = DisplayToggleLib`.
  - `<AdditionalOptions>/FS %(AdditionalOptions)</AdditionalOptions>` (avoids MSVC 14.51 `C2471`).
  - Unique ProjectGuid: `{b9d3e021-5c4f-4a2b-8e7d-234567890b01}`.
  - Files: `DisplayModels.h`, `DisplayLogic.cpp`, `DisplayToggleSettings.h`, `DisplayToggleSettings.cpp`.
- **`namespace DisplayToggleCore`:**
  - `enum class DisplayMode : uint8_t { PcScreen, SecondScreen, Extend, Duplicate };`
    - `ModeTitle(DisplayMode)`: `L"PC Screen"`, `L"Second Screen"`, `L"Extend"`, `L"Duplicate"`.
    - `ModeStateValue(DisplayMode)`: `"internal"`, `"external"`, `"extend"`, `"clone"`.
    - `ModeFromStateValue(std::string_view)` → `std::optional<DisplayMode>`.
    - `ModeSwitchArg(DisplayMode)`: `L"/internal"`, `L"/external"`, `L"/extend"`, `L"/clone"`.
  - `enum class TogglePair : uint8_t { Second = 1, Extend = 2, Duplicate = 3 };`
    - `ParseTogglePair(std::wstring_view)`: `"1"|"second"|"external"` → `Second`; `"2"|"extend"` → `Extend`; `"3"|"duplicate"|"clone"` → `Duplicate` (case-insensitive).
    - `ParsePreviewMode(std::wstring_view)`: `"pc"|"internal"` → `PcScreen`; `"second"|"external"` → `SecondScreen`; `"extend"` → `Extend`; `"duplicate"|"clone"` → `Duplicate`.
    - `PartnerMode(TogglePair)` → `SecondScreen` / `Extend` / `Duplicate`.
    - `ChooseTargetFromCurrent(TogglePair pair, DisplayMode current)`: returns `PartnerMode(pair)` when `current == PcScreen`, else `PcScreen`.
  - `struct ActiveDisplay { std::wstring name; bool internal = false; uint32_t sourceLow = 0; int32_t sourceHigh = 0; uint32_t sourceId = 0; };`
  - `struct DisplaySnapshot { std::vector<ActiveDisplay> displays; std::optional<DisplayMode> topology; };`
    - `ClassifyMode(const DisplaySnapshot&)` → `std::optional<DisplayMode>`:
      - No displays → `std::nullopt`
      - `topology` set → `topology` (Windows' own Win+P topology; authoritative, and required on desktops with no built-in panel, where every monitor is external)
      - Otherwise fall back to output-technology heuristics:
        - Internal only → `PcScreen`
        - External only → `SecondScreen`
        - Both internal & external: if any two displays share the same `(sourceLow, sourceHigh, sourceId)` → `Duplicate`, else `Extend`.
    - `Summary(const DisplaySnapshot&)` → `ModeTitle` or `L"No Display"`.
    - `FormatMonitorNames(const DisplaySnapshot&)` → comma-separated names, or `L"No active monitor detected"` when empty.
  - **Pure verification state machine (`VerifyStateMachine`):**
    - Constants: `kVerifyIntervalMs = 300`, `kStablePollsRequired = 2`, `kRetryAtMs = { 3000, 6500 }`, `kGiveUpMs = 10000`.
    - `enum class VerifyPhase : uint8_t { Switching, Succeeded, Failed };`
    - `struct VerifyTickResult { VerifyPhase phase; bool shouldRetrySwitch = false; bool shouldRecordMode = false; std::optional<DisplayMode> modeToRecord; bool shouldPlaySuccessSound = false; bool shouldPlayFailureSound = false; bool stopTimer = false; };`
    - `class VerifyStateMachine`: constructor `(DisplayMode target, bool initialLaunchSucceeded)`. `Tick(const std::optional<DisplaySnapshot>& snapshot, uint64_t elapsedMs)`:
      - If already `Succeeded`/`Failed`, no-op.
      - If `snapshot` has value, save as latest snapshot.
      - If `latestSnapshot.mode == target`: increment `matchStreak`; when `matchStreak >= 2`, transition to `Succeeded`, `shouldRecordMode=true`, `modeToRecord=target`, `shouldPlaySuccessSound=true`, `stopTimer=true`.
      - Else: reset `matchStreak = 0`. If `elapsedMs >= 10000`, transition to `Failed`, if `latestSnapshot.mode` exists set `shouldRecordMode=true, modeToRecord=*actual`, `shouldPlayFailureSound=true`, `stopTimer=true`. Else if `retries < 2 && elapsedMs >= kRetryAtMs[retries]`, increment `retries`, `shouldRetrySwitch=true`.
  - **Platform helpers (in `DisplayLogic.cpp`):**
    - `IsInternalOutputTech(DISPLAYCONFIG_VIDEO_OUTPUT_TECHNOLOGY)` (`INTERNAL`, `DISPLAYPORT_EMBEDDED`, `UDI_EMBEDDED`, `LVDS`).
    - `QueryCurrentTopology()` → `std::optional<DisplayMode>` from `QueryDisplayConfig(QDC_DATABASE_CURRENT, ..., &topologyId)` (`DISPLAYCONFIG_TOPOLOGY_INTERNAL|EXTERNAL|EXTEND|CLONE` → `PcScreen|SecondScreen|Extend|Duplicate`).
    - `QueryDisplaySnapshot()` → `std::optional<DisplaySnapshot>` (sets `topology = QueryCurrentTopology()`) using `GetDisplayConfigBufferSizes` / `QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, ...)` / `DisplayConfigGetDeviceInfo(DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME)`. Fallback names: `L"Built-in Display"` / `L"External Display"`.
    - `GetStateFilePath()` → `%TEMP%\display_mode.txt`. `ReadConfirmedMode()` / `RecordConfirmedMode(DisplayMode)`.
    - `ChooseTargetMode(TogglePair pair)` → uses `ClassifyMode(QueryDisplaySnapshot())`, falls back to `ReadConfirmedMode()`, falls back to `PartnerMode(pair)`.
    - `LaunchDisplaySwitch(DisplayMode target)` → `CreateProcessW` launching `DisplaySwitch.exe /internal|/external|/extend|/clone` with `CREATE_NO_WINDOW` (pass writable command line buffer, close process/thread handles cleanly, return `true` iff launched).
  - **`DisplayToggleSettings.h` / `DisplayToggleSettings.cpp`:**
    - Mirror `src/modules/powerdisplay/PowerDisplayLib/PowerDisplaySettings.{h,cpp}` style (strict RFC-8259 parser/serializer, BOM-tolerant, preserves unrelated top-level and `properties` keys, atomic `.tmp` + `MoveFileExW(REPLACE_EXISTING | WRITE_THROUGH)`).
    - `struct HotkeyConfig { bool win = true; bool ctrl = true; bool alt = false; bool shift = true; uint32_t code = 0x44; std::wstring key = L"D"; };`
    - `struct DisplayToggleSettings { int toggleMode = 1; bool playSound = true; HotkeyConfig activationShortcut; };`
    - `GetDefaultSettingsPath()` → `%LOCALAPPDATA%\Microsoft\PowerToys\DisplayToggle\settings.json`.
    - `ParseSettingsJson`, `SerializeSettingsJson`, `LoadSettings`, `SaveSettings`. Clamp `toggleMode` to `[1, 3]`.

### 2.2 `DisplayToggle.UnitTests` (`tests\DisplayToggle\DisplayToggle.UnitTests.dll`)
- Unique ProjectGuid: `{b9d3e021-5c4f-4a2b-8e7d-234567890b02}`.
- Same `CppUnitTest.h` `CAExcludePath` + `26466` suppression as `PowerDisplay.UnitTests.vcxproj`.
- Required tests:
  - `TogglePairAndPreviewParsing` (all aliases, case-insensitive, invalid inputs).
  - `ClassifyModeAllTopologies` (empty, internal-only, external-only, extend distinct sources, duplicate shared source, monitor name formatting).
  - `VerifyStateMachineImmediateStabilization` (1 poll stays `Switching`, 2nd consecutive poll transitions to `Succeeded` + records + plays success chime).
  - `VerifyStateMachineFlappingResetsStreak`.
  - `VerifyStateMachineRetriesAt3000And6500AndFailsAt10000` (exact retry triggers, records actual active mode on failure, plays failure sound).
  - `VerifyStateMachineInitialLaunchFailureStartsFailed`.
  - `StateFileRoundTrip` (temp file path override or helper).
  - `SettingsJsonDefaultsClampingPreservationAndAtomicSave` (missing/malformed/BOM/strict RFC-8259 rejection/unrelated key preservation/mode clamp 0→1, 9→3).

### 2.3 `DisplayToggleModuleInterface` (`PowerToys.DisplayToggleModuleInterface.dll`)
- Pure C++23, **ATL-free**, modeled cleanly on `src/modules/powerdisplay/PowerDisplayModuleInterface/`.
- Unique ProjectGuid: `{b9d3e021-5c4f-4a2b-8e7d-234567890b03}`.
- Implements `PowertoyModuleIface`:
  - `get_name()` → `L"Display Toggle"`
  - `get_key()` → `L"DisplayToggle"`
  - `is_enabled_by_default()` → `true`
  - `enable()` / `disable()` / `is_enabled()` (tracks `m_enabled`, loads settings)
  - `get_hotkeys(buffer, buffer_count)` → 1 hotkey (`id = 1`, `activation_shortcut` defaulting to `Win+Ctrl+Shift+D`)
  - `on_hotkey(size_t hotkeyId)` → when enabled and `hotkeyId == 1`, spawns `<exeDir>\PowerToys.DisplayToggle.exe --mode <toggleMode>` (plus `--no-sound` if `!playSound`) via `CreateProcessW`, closing returned handles immediately (no long-lived daemon needed!).
  - `set_config(const wchar_t* config)` → parses updated settings JSON (`toggle_mode`, `play_sound`, `activation_shortcut`) via `DisplayToggleCore::ParseSettingsJson`.
  - `get_config(wchar_t* buffer, int* buffer_size)` → returns JSON config string matching PowerToys convention.
  - Export `powertoy_create()` cleanly (zero ATL, check `module_interface` header in `src/modules/interface/powertoy_module_interface.h`).
  - Include `Trace` stub matching `PowerDisplayModuleInterface` (no-op or lightweight ETW if needed — check `PowerDisplayModuleInterface/Trace.{h,cpp}`).

---

## 3. Sub-task `T12.2b`: Native Overlay Executable (`PowerToys.DisplayToggle.exe`)
**Allowed edits:** `src/modules/DisplayToggle/DisplayToggle/**`.
**Depends on:** `T12.1` (`Sound.lib`) and `T12.2a` (`DisplayToggleLib.lib`) compiled in `x64\Debug\`.

- `DisplayToggle.vcxproj`:
  - Windows subsystem (`SubSystem=Windows`, `wWinMain`), `OutDir = $(RepoRoot)$(Platform)\$(Configuration)\`, `IntDir = $(Platform)\$(Configuration)\DisplayToggle\`, `TargetName = PowerToys.DisplayToggle`.
  - Unique ProjectGuid: `{b9d3e021-5c4f-4a2b-8e7d-234567890b04}`.
  - Links `DisplayToggleLib.lib`, `Sound.lib`, `xaudio2.lib`, `ole32.lib`, `user32.lib`, `gdi32.lib`, `shell32.lib`.
  - Embeds `..\Assets\DisplayToggle.ico` via `DisplayToggle.rc` + `resource.h` and Per-Monitor DPI v2 manifest (`DisplayToggle.manifest`).
- **CLI resolution:**
  1. `--mode <val>` or `--mode=<val>` (via `ParseTogglePair`).
  2. Else `DISPLAY_TOGGLE_MODE` env var.
  3. Else `LoadSettings(GetDefaultSettingsPath()).toggleMode`.
  4. Else `TogglePair::Second` (`1`).
  - `--preview [pc|second|extend|duplicate]` (no switching; if omitted or invalid mode name, uses `ClassifyMode(QueryDisplaySnapshot())` falling back to `PcScreen`).
  - `--no-sound` (suppresses chime playback; also respects `!settings.playSound` when no `--mode` override disables it).
- **Overlay window (`OverlayWindow.{h,cpp}`):**
  - Exact visual fidelity to `YongHee-Kim/DisplayToggle/src/overlay.rs`:
    - Class `DisplayToggleOverlayClass`, closes any previous instance via `FindWindowW` + `PostMessageW(WM_CLOSE)`.
    - ExStyle: `WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT`; Style: `WS_POPUP | WS_VISIBLE`.
    - Geometry: `winW = clamp(screenW * 0.38, 520, 760)`, `winH = clamp(winW * 0.36, 200, 270)` (centered on primary screen), rounded region radius `32`, layered alpha `MAX_ALPHA = 238`.
    - Colors:
      - Background: `RGB(20, 22, 30)`, Border (2px): `RGB(58, 65, 84)`, Top accent bar (`8px`).
      - Pending: `RGB(250, 204, 21)`, Fail: `RGB(248, 113, 113)`.
      - Mode accents: `PcScreen RGB(52, 211, 153)`, `SecondScreen RGB(56, 189, 248)`, `Extend RGB(167, 139, 250)`, `Duplicate RGB(251, 146, 60)`.
      - Title text: `RGB(248, 250, 252)`.
    - Text (Segoe UI, ClearType, clean GDI font/pen/brush RAII destruction):
      - `Switching`: `SWITCHING TO <TARGET>...` (animated 1–3 dots every 400 ms) / `Now: <summary>` / `<monitor names>`
      - `Succeeded`: `✔  SWITCHED` / `<summary>` / `<monitor names>`
      - `Failed`: `✖  FAILED TO SWITCH TO <TARGET>` / `Still: <summary>` / `<monitor names>`
    - Timers:
      - `TIMER_POLL_ID` (`25 ms`): fade-out (`220 ms`) once clicked, mouse-arm guard (ignore buttons already held at launch until released), polls `GetAsyncKeyState` for all 5 mouse buttons (`LBUTTON`, `RBUTTON`, `MBUTTON`, `XBUTTON1`, `XBUTTON2`).
      - `TIMER_VERIFY_ID` (`300 ms`): drives `DisplayToggleCore::VerifyStateMachine`, calls `LaunchDisplaySwitch(target)` on retry, `RecordConfirmedMode` on record, plays exact chime via `PowerToys::Sound::SoundPlayer::PlayPreset(...)` (`DisplayToggleSecond` / `DisplayTogglePc` / `DisplayToggleExtend` / `DisplayToggleDuplicate` / `DisplayToggleFailure`).
      - `TIMER_RECENTER_ID` (`1500 ms`): one-shot recenter (also recenter on `WM_DISPLAYCHANGE`).
    - On window close / fade complete: call `soundPlayer.WaitUntilDrained(700)` only if a chime started recently (so instant click doesn't cut off a bell mid-note), then `soundPlayer.Shutdown()`.

## 4. Worker Verification Commands
Compile assigned `.vcxproj` files only (do not run full solution build):
```powershell
MSBuild.exe "<path.vcxproj>" /p:Configuration=Debug /p:Platform=x64 /p:BuildProjectReferences=false /p:SkipLongPathsCheck=true "/p:SolutionDir=E:\Depot\TailoredPowerToys\" /m:1 /nr:false
```
Report exact exit codes, warning counts (must be 0 under `/W4 /WX`), and list every file created.
