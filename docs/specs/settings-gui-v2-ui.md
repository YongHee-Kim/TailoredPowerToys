# Spec: Settings GUI v2 — Main UI (`TS.8a`)

## Scope & Constraints (Read Carefully!)
- **Allowed directory ONLY:** `src/settings-ui/`
- **Do NOT modify:** `PowerToys.slnx`, `TASKBOARD.md`, `vcpkg.json`, `NOTICE.md`, `docs/`, `src/common/`, `src/runner/`, or any module directory.
- **Branch isolation:** Do **NOT** inspect `main` or git history. Work strictly from files on `tailored` and this spec.
- **EXPLICIT SCOPE BOUNDARY:** Implement **ONLY the Main UI** (top menu bar + left Shortcut Ledger panel for key mapping + right 4×4 Quick-Settings Icon Grid + About modal). **Do NOT implement individual module settings pages yet** (`TS.8b` is explicitly deferred until the owner requests it).
- **Target OS & Arch:** Windows 11 only (`10.0.22000.0` min, `10.0.26100.0` SDK), `x64` and `ARM64` only. Pure native C++23 (`stdcpplatest`, `/W4 /WX`, Code Analysis enabled). Zero C#, zero .NET, zero ATL.

## Assets & Dependencies (`SettingsUI.vcxproj` + `SettingsUI.rc` + `resource.h`)
All visual assets are already committed in `src/settings-ui/SettingsUI/Resources/`:
- `PowerToys.Settings.ico` (`IDI_SETTINGS_APP 101 ICON "Resources\\PowerToys.Settings.ico"`)
- `icons@2x.png` (`512×256` RGBA, `8×4` grid of `64×64` Smooth Stencil cells) (`IDR_ICONS_ATLAS_2X 201 RCDATA "Resources\\icons@2x.png"`)
- `ShareTechMono-Regular.ttf` (`IDR_FONT_SHARE_TECH_MONO 202 RCDATA "Resources\\ShareTechMono-Regular.ttf"`)
- `VT323-Regular.ttf` (`IDR_FONT_VT323 203 RCDATA "Resources\\VT323-Regular.ttf"`)

Update `src/settings-ui/SettingsUI/SettingsUI.vcxproj`:
- Link the **existing shared sound engine** (`src/common/Sound/Sound.vcxproj`, GUID `{a8c2d910-4b3e-4f1a-9d6c-123456789a01}`) — do **NOT** duplicate `SoundSynth`/`SoundPlayer`!
  - Add `<ProjectReference Include="$(RepoRoot)src\common\Sound\Sound.vcxproj">`
  - Add `$(RepoRoot)src\common\Sound` to `AdditionalIncludeDirectories`
  - Add `$(BinRoot)` to `AdditionalLibraryDirectories`
  - Add `Sound.lib;xaudio2.lib;windowscodecs.lib;` to `AdditionalDependencies`
- Keep `SettingsUI.UnitTests.vcxproj` compiling cleanly without touching its pure tests.

## File Architecture (`src/settings-ui/SettingsUI/`)
Keep pure core files from `TS.6` (`JsonDoc`, `Hotkey`, `ModuleCatalog`, `GridLayout`, `SettingsModel`) untouched unless a tiny helper getter is needed. Add/refactor:

### 1. `Theme.h` / `Theme.cpp`
- **Locked palette: Overseer (dark only; a light scheme was added on 2026-12-23, see [visual-identity.md](visual-identity.md#3-colour)).** NO Phosphor Green, NO Amber, NO light/dark sync, NO palette switcher, **NO CRT scanlines**.
- Exact tokens (single struct/table in `Theme.h`, no raw hex scattered in view code):
  - `bgVoid` = `#08111F` (`ImVec4` + `RGB(0x08, 0x11, 0x1F)` for DWM `COLORREF` — remember `COLORREF` is `0x00BBGGRR`!)
  - `bgPanel` = `#0E1B30`
  - `bgRaised` = `#152742`
  - `lineDim` = `#2C4A78`
  - `fgMid` = `#8FA8CC`
  - `fgPrimary` = `#F5C518`
  - `fgHot` = `#FFF1B0`
  - `stateWarn` = `#FF9F43`
  - `stateError` = `#FF5A4D`
- `ApplyOverseerStyle(float dpiScale)` — sharp industrial terminal aesthetic (small rounding `0..2 px`, crisp 1 px `lineDim` borders, gold `fgPrimary` active accents, clear contrast >= 4.5:1).
- `ApplyOverseerWindowChrome(HWND hwnd)` — always sets:
  - `DWMWA_USE_IMMERSIVE_DARK_MODE` (`20`) = `TRUE`
  - `DWMWA_WINDOW_CORNER_PREFERENCE` (`33`) = `DWMWCP_ROUND`
  - `DWMWA_BORDER_COLOR` (`34`) = `RGB(0x2C, 0x4A, 0x78)`
  - `DWMWA_CAPTION_COLOR` (`35`) = `RGB(0x08, 0x11, 0x1F)`

### 2. `Fonts.h` / `Fonts.cpp`
- Load `IDR_FONT_SHARE_TECH_MONO` and `IDR_FONT_VT323` from `RCDATA` via `FindResourceW` / `LoadResource` / `LockResource` / `SizeofResource`.
- **CRITICAL:** Set `ImFontConfig::FontDataOwnedByAtlas = false` when calling `AddFontFromMemoryTTF` so ImGui never calls `IM_FREE()` on Win32 resource memory!
- Build:
  - `bodyFont`: `ShareTechMono-Regular.ttf` at `15.0f * dpiScale`, merging `C:\Windows\Fonts\segoeui.ttf` and `C:\Windows\Fonts\malgun.ttf` (if present, `MergeMode = true`) for non-Latin glyph fallback.
  - `displayFont`: `VT323-Regular.ttf` at `22.0f * dpiScale` (headers, brand title, About modal).
- Rebuild cleanly if DPI changes (clear atlas + re-add + `ImGui_ImplDX11_InvalidateDeviceObjects()` or let ImGui 1.92 dynamic atlas handle `FontScaleDpi` cleanly!).

### 3. `IconAtlas.h` / `IconAtlas.cpp`
- Decode embedded `IDR_ICONS_ATLAS_2X` (`icons@2x.png`, `512×256` RGBA, `8×4` cells of `64×64`) using **WIC** (`IWICImagingFactory` → `IWICStream::InitializeFromMemory` → `CreateDecoderFromStream` → `GetFrame(0)` → `IWICFormatConverter` to `GUID_WICPixelFormat32bppRGBA` → `CopyPixels`) into a `D3D11_USAGE_IMMUTABLE` `ID3D11Texture2D` + `ID3D11ShaderResourceView`.
- **Smooth Stencil rendering:** standard linear filtering (`AddImage`, NO point-sampler override).
- API:
  - `bool Initialize(HINSTANCE hInst, ID3D11Device* device);`
  - `void Shutdown() noexcept;`
  - `void DrawIcon(ImDrawList* dl, int atlasIndex, ImVec2 pMin, ImVec2 pMax, ImU32 tint) const;`
  - `void DrawModuleIcon(ImDrawList* dl, const ModuleDescriptor& desc, ImVec2 pMin, ImVec2 pMax, bool isOn, bool isInstalled) const;`
    - Base tint: `isInstalled ? (isOn ? bgVoid : fgMid) : withAlpha(fgMid, 0.35f)`.
    - **2-pass accent layer:** if `desc.accent.atlasIndex >= 0` (i.e., `color_picker` → slot `25`), draw slot `25` on top at the exact same rect tinted to `desc.accent.colorOnRgb` (`#005CE6`) when ON, or `desc.accent.colorOffRgb` (`#38B6FF`) when OFF (at `0.35f` alpha if not installed).
- UI glyph indices (from `icons.json`):
  - `ui_gear=13`, `ui_keycap=14`, `ui_warning=15`, `ui_lock=16`, `ui_drag_grip=17`, `ui_back=18`, `ui_check=19`, `ui_cross=20`, `ui_hazard=21`, `ui_folder=22`, `ui_reset=23`, `ui_sound=24`.

### 4. `RunnerLink.h` / `RunnerLink.cpp`
- `HWND FindRunnerWindow() noexcept;` (`FindWindowW(kRunnerTrayWindowClassName, nullptr)`)
- `bool SendReloadSettingsCommand() noexcept;` (`PostMessageW(hwnd, WM_COMMAND, 40008, 0)`)
- `bool SendClosePowerToysCommand() noexcept;` (`PostMessageW(hwnd, WM_COMMAND, 40001, 0)`)
- `bool SendCopyDataJson(HWND senderHwnd, std::string_view utf8Json) noexcept;`
  - Converts UTF-8 → UTF-16 (`std::wstring`).
  - Validates byte length `> 0 && <= 1 MiB`.
  - Calls `SendMessageTimeoutW(trayHwnd, WM_COPYDATA, reinterpret_cast<WPARAM>(senderHwnd), reinterpret_cast<LPARAM>(&cds), SMTO_ABORTIFHUNG, 2000, &result)` with `cds.dwData = 0x54505431ULL`.

### 5. `HotkeyCapture.h` / `HotkeyCapture.cpp`
- Scoped `WH_KEYBOARD_LL` hook installed **only** while actively capturing a shortcut row!
- Uses a singleton/static pointer with guaranteed unhook in `Cancel()` / destructor / `WM_ACTIVATE(WA_INACTIVE)` / 15 s timeout.
- While active:
  - Swallows keydown/syskeydown events so `Win+...` chords don't trigger Start Menu / shell shortcuts.
  - Tracks live `win`, `ctrl`, `alt`, `shift` state from `GetAsyncKeyState` + the incoming `vkCode`.
  - `Esc` (without modifiers) → cancels capture (`CaptureResult::Canceled`).
  - `Backspace` or `Delete` (without modifiers) → clears binding to unassigned (`code = 0`, `CaptureResult::Cleared`).
  - Any valid non-modifier key (with `>= 1` modifier, OR `F13..F24` alone) → commits (`CaptureResult::Committed`).
  - Auto-expires after `15000 ms` (`CaptureResult::Canceled`).
- `bool ProbeSystemHotkeyConflict(const HotkeyChord& chord) noexcept;`
  - Returns `false` if unassigned.
  - Calls `RegisterHotKey(nullptr, kProbeId, mods | MOD_NOREPEAT, chord.code)`: if it succeeds, immediately calls `UnregisterHotKey(nullptr, kProbeId)` and returns `false`; if it fails with `ERROR_HOTKEY_ALREADY_REGISTERED`, returns `true`.

### 6. `AppState.h`, `App.{h,cpp}`, `main.cpp`
- **COM init:** `CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE)` at startup (required for WIC `IconAtlas` and `ShellExecuteW`), and release `IconAtlas` + all COM objects before `CoUninitialize()`.
- **Single instance:** `Local\PowerToys_SettingsUI_InstanceMutex` (restores existing window if already running).
- **Window:** class `kSettingsWindowClassName`, title `L"Tailored PowerToys — Settings Terminal"`, icon `IDI_SETTINGS_APP`, default size `1140×740` (DPI-scaled), min `860×560`.
- **Sound:** `PowerToys::Sound::SoundPlayer soundPlayer;` (initialized from `src/common/Sound/`).
  - Pre-respect `uiState.sound` and `uiState.volume / 100.0f`.
  - Rate-limit `UiHoverTick` to `>= 60 ms` between plays.
  - Play sounds **only** on direct user actions (`UiTileOn`, `UiTileOff`, `UiHoverTick`, `UiMenuOpen`, `UiDragPickup`, `UiDropSwap`, `UiCaptureStart`, `UiCaptureSaved`, `UiCancel`, `UiError`, `UiBootSplash` when boot splash enabled). External `settings.json` reloads are silent.
- **State files:**
  - General: `%LOCALAPPDATA%\Microsoft\PowerToys\settings.json` (watched via `FileWatcher`, 500 ms self-write suppression, 150 ms debounce).
  - Per-module: `%LOCALAPPDATA%\Microsoft\PowerToys\<ModuleKey>\settings.json` (read all on startup & on reload; atomic write on shortcut/enum/bool edit + `RunnerLink::SendCopyDataJson` using `BuildRunnerPowertoysIpcJson`).
  - UI state: `%LOCALAPPDATA%\Microsoft\PowerToys\SettingsUI\ui_state.json` (loaded on startup; saved atomically with 300 ms debounce on module order change/reset, boot splash, sound, volume).
- **Idle CPU & Animations:**
  - `io.IniFilename = nullptr; io.LogFilename = nullptr;`
  - Low-CPU `MsgWaitForMultipleObjects` loop (wait when idle, wake on Win32 input/timers/watcher/active capture timeout/toast/animation).
  - Check `SPI_GETCLIENTAREAANIMATION` (if disabled, animations are instant).
  - Optional 600 ms boot splash (OFF by default; any key/click skips immediately).
  - Keep a brief bottom-right toast banner above the footer (e.g., `This module is not installed`, `Saved`, `Couldn't save`) that auto-dismisses after ~2.2 s and stops requesting frames once expired.

### 7. Views (`src/settings-ui/SettingsUI/Views/`)
The look is defined in [visual-identity.md](visual-identity.md). The window has the same frame as the [Shortcut Guide](shortcut-guide.md). Both take their sizes and the column layout from `PanelLayout.h`, so change them there. Default size `1240×740`, minimum `860×600` logical pixels.

1. **`HeaderFooter.cpp`**:
   - Header (48 px): the `Main` and `About` menus, a search box, and `Conflicts: N` at the right edge when there are any (click to show only those rows).
   - `Main`: `Open settings.json`, `Open settings folder`, `Appearance ▸` (boot splash, sound effects, volume, language), `Reset module order`, `Close PowerToys`.
   - `About`: `Update`, `About Tailored PowerToys`.
   - Search (`Ctrl+F`): every word must match the module name, the action or the keys. `ctrl+shift s` is three words.
   - Footer (36 px): a hint at the left and `Reset keymap to default` at the right.
2. **`ModuleList.cpp`** (left, fixed 232 px, not resizable):
   - One 32 px row per module: icon, name, switch. No state text. On = `fgHot` text and a yellow switch, off = `fgMid`, not installed = dimmed without a switch.
   - Click, `Space` or `Enter` toggles (`ToggleModuleSlot`, `UiTileOn`/`UiTileOff`). A module that is not installed shows the toast `This module is not installed`.
   - Drag changes the order (`MoveGridSlot`, saved as `grid` in `ui_state.json`). The shortcuts at the right follow the same order.
   - Right-click shows one item, `Go To Settings`. It is disabled until the module has a settings page.
   - Tooltip: description, not-installed note, last write error.
3. **`ShortcutPanel.cpp`** (right):
   - All shortcuts, grouped by module, in up to three balanced columns. No tabs. Modules without shortcuts have no group. Rows of a module that is off are dimmed but editable; rows of a module that is not installed are disabled.
   - **Chord row:** click to capture (`UiCaptureStart`), then press the keys. `Esc` cancels, `Backspace` clears, a second click cancels.
   - **Enum row:** click for a list. **Bool row:** click to switch.
   - A reset icon appears on every row that differs from its default.
   - Red keys and `ui_warning`: another row uses the same keys. Orange: `RegisterHotKey` reports that the keys are taken.
   - On every commit: read the latest `<ModuleKey>\settings.json`, patch it, write atomically, push it with `RunnerLink::SendCopyDataJson`, recompute conflicts, show a toast. An existing file that can't be read is never replaced.
4. **`ResetKeymapModal.cpp`**: reloads from disk, then lists every row that differs from its default (`Shortcut`, `Now`, `Default`) with `Cancel` (focused) and `Reset`. `Esc` cancels. `ResetKeymapToDefault` writes only the modules that changed and keeps their other settings.
5. **`Overlays.cpp`**: toast and boot splash. **`Widgets.cpp`**: keycaps, switch, headings, dialogs and buttons, shared with module windows.
6. **`AboutModal.cpp`**: brand line, version, supported Windows, number of installed modules, credits for Dear ImGui and the fonts, and `Close`.
7. **`UpdateModal.cpp`**: installed and latest version, one line that says what is happening, a progress bar while downloading, and the release notes without Markdown marks. `Check again` and `View on GitHub` at the left, `Close` (`Cancel` while busy) at the right. `Download and install` is the main action; `Reinstall` is a plain button.

## Verification (Worker)
Build ONLY `SettingsUI.vcxproj` in `x64 Debug` (do NOT touch `PowerToys.slnx` or rebuild `src/common/`):
```powershell
. .\tools\build\build-common.ps1; Ensure-VsDevEnvironment | Out-Null
msbuild.exe src\settings-ui\SettingsUI\SettingsUI.vcxproj /p:Platform=x64 /p:Configuration=Debug /p:BuildProjectReferences=false '/p:SolutionDir=E:\Depot\TailoredPowerToys\' /m /nr:false /nologo '/clp:Summary;ErrorsOnly;WarningsOnly'
```
Confirm:
- Exit `0`, `0 Warning(s)`, `0 Error(s)`
- `artifacts\bin\x64\Debug\PowerToys.Settings.exe` exists (report exact byte size)
- `0` `#include <atl` hits and `0` `<Platform>Win32</Platform>` hits in `src/settings-ui/`
- Report exact created/modified files.
