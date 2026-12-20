# Spec: Native C++ Color Picker (`T2.2`)

## Scope & Constraints
- **Allowed directory:** `src/modules/colorPicker/` only.
- **Do NOT modify:** `PowerToys.slnx`, `TASKBOARD.md`, `docs/`, `src/common/`, `src/runner/`, or other modules.
- **Target OS & Arch:** Windows 11 only (`10.0.22000.0` min, `10.0.26100.0` SDK), `x64` and `ARM64` only. No `Win32` configs, no Win10 shims, no x86/x64-only intrinsics/asm, clean 64-bit casts (`INT_PTR`/`LONG_PTR`/`LPARAM`).
- **Pure native C++23 (`stdcpplatest`, `/W4 /WX`).** Zero C#, zero .NET, zero third-party packages beyond what is already in `packages/` and `vcpkg_installed/`.

## Projects & GUIDs

### 1. `src/modules/colorPicker/ColorPicker/ColorPicker.vcxproj`
- Existing GUID: `{655c9af2-18d3-4da6-80e4-85504a7722ba}`
- Output: `$(RepoRoot)$(Platform)\$(Configuration)\PowerToys.ColorPicker.dll`
- Ensure NO `Win32` configs, NO `SpectreMitigation`, `-NoProfile` on `convert-resx-to-rc.ps1`.
- Update `src/modules/colorPicker/ColorPicker/dllmain.cpp`:
  - Change `sei.lpFile` in `launch_process()` from `L"WinUI3Apps\\PowerToys.ColorPickerUI.exe"` to `L"PowerToys.ColorPickerUI.exe"`.
  - Initialize `m_hProcess = nullptr;` in constructor.
  - Guard `enable()` against double launch if `is_process_running()` is true.
  - Close `m_hProcess` and event handles (`send_telemetry_event`, `m_hInvokeEvent`, `m_hAppTerminateEvent`) cleanly in `disable()` / `destroy()`.
  - Harden `parse_hotkey()` with per-field `json::has` checks (default `Win+Shift+C` = `code 0x43`, preserve `code == 0` cleared shortcut semantics).
  - Keep `get_key()` returning `ColorPickerConstants::ModuleKey` (`L"ColorPicker"`).

### 2. `src/modules/colorPicker/ColorPickerUI/ColorPickerUI.vcxproj`
- New GUID: `{c3f6e9a4-ad5f-4e3c-b074-9f5d8c6b0e32}`
- `ConfigurationType`: `Application`, `SubSystem`: `Windows`, `TargetName`: `PowerToys.ColorPickerUI`
- `OutDir`: `$(RepoRoot)$(Platform)\$(Configuration)\`
- `x64` and `ARM64` only.
- References: `logger.vcxproj` (`{d9b8fc84-322a-4f9f-bbb9-20915c47ddfd}`), `SettingsAPI.vcxproj` (`{6955446d-23f7-4023-9bb3-8657f904af99}`), `Themes.vcxproj` (`{98537082-0fdb-40de-abd8-0dc5a4269bab}`), `Display.vcxproj` (`{caba8dfb-823b-4bf2-93ac-3f31984150d9}`).
- Imports: `deps\spdlog.props`, `packages\Microsoft.Windows.CppWinRT.2.0.250303.1`, `packages\Microsoft.Windows.ImplementationLibrary.1.0.260126.7`.
- Link: `d2d1.lib`, `dwrite.lib`, `dwmapi.lib`, `shlwapi.lib`, `uxtheme.lib`, `gdi32.lib`, `user32.lib`, `shell32.lib`.
- Assets: `CopyFileToFolders` `Assets\ColorPicker\colorPicker.cur` and `Assets\ColorPicker\icon.ico` to `$(OutDir)\Assets\ColorPicker\`.

### 3. `src/modules/colorPicker/ColorPicker.UnitTests/ColorPicker.UnitTests.vcxproj`
- New GUID: `{d4a7fa15-be60-4f4d-c185-0a6e9d7c1f43}`
- `NativeUnitTestProject` (follow `src/runner/UnitTests/UnitTests-Runner.vcxproj` style).
- `OutDir`: `$(RepoRoot)$(Platform)\$(Configuration)\tests\ColorPicker\`
- `TargetName`: `ColorPicker.UnitTests`
- Compiles shared pure logic (`ColorFormatEngine.h`/`.cpp` and `ColorPickerSettings.h`/`.cpp`) and tests:
  - All 16 default formats on `#000000`, `#ffffff`, `#ff0000`, and `#3498db`.
  - Custom format tokens (`%ReX`, `%GrX`, `%BlX`, `%Reff`, `%Grff`, `%Blff`, `%Na`, `%Dv`, `%Dr`, trailing `%`, unknown token passthrough).
  - Settings JSON parse/serialize, defaults on missing/malformed JSON, bare-bool vs `{"value": bool}` acceptance for `changecursor`/`showcolorname`, enum clamping, `colorhistorylimit` clamping `[1, 100]`, `visiblecolorformats` preservation.
  - `colorHistory.json` round-trip, prepend deduplication, limit truncation, malformed entry skipping.

## Functional Design

### Color Math & Formatter Engine (`ColorFormatEngine.h` / `ColorFormatEngine.cpp` — pure C++)
- `struct RgbColor { uint8_t r = 0, g = 0, b = 0, a = 255; };`
- Implement exact upstream PowerToys color math:
  - `ConvertToCMYKColor`, `ConvertToHSVColor` / `ConvertToHSBColor`, `ConvertToHSIColor`, `ConvertToHSLColor`, `ConvertToHWBColor`, `ConvertToNaturalColor` (`NCol`), `ConvertSRGBToLinearRGB`, `ConvertToCIEXYZColor` (sRGB D65), `ConvertToCIELABColor` (reference white `0.9504559270516717, 1.0, 1.0890577507598784`), `ConvertToOklabColor`, `ConvertToOklchColor`.
  - `GetColorName(RgbColor)`: compact nearest-match named-color table (~40–60 common named colors in RGB/Euclidean distance) for `%Na` and `showcolorname`.
- Implement `%??[fmt]` grammar matching upstream `ColorFormatHelper`:
  - Parameter codes: `Re`, `Gr`, `Bl`, `Al`, `Cy`, `Ma`, `Ye`, `Bk`, `Hu`, `Hn`, `Si`, `Sl`, `Sb`, `Br`, `In`, `Ll`, `Va`, `Wh`, `Bn`, `Lc`, `Ca`, `Cb`, `Lo`, `Oa`, `Ob`, `Oc`, `Oh`, `Xv`, `Yv`, `Zv`, `Dr` (`R*65536+G*256+B`), `Dv` (`R+G*256+B*65536`), and `%Na` (replaced with `GetColorName`).
  - Formatters: `b` (0–255), `h` (1-digit lower hex `val/16`), `H` (1-digit upper hex `val/16`), `x` (2-digit lower hex), `X` (2-digit upper hex), `f` (float `0.##`, up to 2 decimals with leading 0), `F` (float `.##`), `p` (percent default), `i` (rounded integer, normalizing `-0` to `0`), `s` (string).
- Exact 16 default formats (preserving upstream order/names):
  | Name | Default Enabled | Default Format |
  | --- | --- | --- |
  | `HEX` | `true` | `%Rex%Grx%Blx` |
  | `RGB` | `true` | `rgb(%Re, %Gr, %Bl)` |
  | `HSL` | `true` | `hsl(%Hu, %Sl%, %Ll%)` |
  | `HSV` | `false` | `hsv(%Hu, %Sb%, %Va%)` |
  | `CMYK` | `false` | `cmyk(%Cy%, %Ma%, %Ye%, %Bk%)` |
  | `HSB` | `false` | `hsb(%Hu, %Sb%, %Br%)` |
  | `HSI` | `false` | `hsi(%Hu, %Si%, %In%)` |
  | `HWB` | `false` | `hwb(%Hu, %Wh%, %Bn%)` |
  | `NCol` | `false` | `%Hn, %Wh%, %Bn%` |
  | `CIEXYZ` | `false` | `XYZ(%Xv, %Yv, %Zv)` |
  | `CIELAB` | `false` | `CIELab(%Lc, %Ca, %Cb)` |
  | `Oklab` | `false` | `oklab(%Lo, %Oa, %Ob)` |
  | `Oklch` | `false` | `oklch(%Lo, %Oc, %Oh)` |
  | `VEC4` | `false` | `(%Reff, %Grff, %Blff, 1f)` |
  | `Decimal` | `false` | `%Dv` |
  | `HEX Int` | `false` | `0xFF%ReX%GrX%BlX` |
- Note on `VEC4` (`%Reff`): first `f` is formatter (`0.##`), second `f` is literal `'f'`, producing e.g. `(0.2f, 0.6f, 0.86f, 1f)`. Make sure the parser consumes 1 optional formatter char only!
- Also include `ParseHistoryColor("A|R|G|B")` and `FormatHistoryColor(RgbColor)`.

### Settings JSON & History (`ColorPickerSettings.h` / `ColorPickerSettings.cpp` — pure C++)
- Path: `%LOCALAPPDATA%\Microsoft\PowerToys\ColorPicker\settings.json`
- History path: `%LOCALAPPDATA%\Microsoft\PowerToys\ColorPicker\colorHistory.json`
- Schema:
  ```json
  {
    "name": "ColorPicker",
    "version": "1.0",
    "properties": {
      "ActivationShortcut": { "win": true, "ctrl": false, "alt": false, "shift": true, "code": 67, "key": "C" },
      "changecursor": { "value": false },
      "copiedcolorrepresentation": "HEX",
      "activationaction": 1,
      "primaryclickaction": 0,
      "middleclickaction": 1,
      "secondaryclickaction": 2,
      "colorhistorylimit": 20,
      "showcolorname": { "value": false },
      "visiblecolorformats": {
        "HEX": { "Key": true, "Value": "%Rex%Grx%Blx" },
        "RGB": { "Key": true, "Value": "rgb(%Re, %Gr, %Bl)" },
        "HSL": { "Key": true, "Value": "hsl(%Hu, %Sl%, %Ll%)" }
      }
    }
  }
  ```
- Enums:
  - `ActivationAction`: `0 = OpenEditor`, `1 = OpenColorPicker` (default `1`).
  - `ClickAction`: `0 = PickColorThenEditor`, `1 = PickColorAndClose`, `2 = Close`.
- Defaults: `primaryclickaction = 0`, `middleclickaction = 1`, `secondaryclickaction = 2`, `colorhistorylimit = 20` (clamped `[1, 100]`), `copiedcolorrepresentation = "HEX"`.
- Accept both bare bool and `{"value": bool}` for `changecursor` and `showcolorname` on read.
- `colorHistory.json`: JSON array of `"A|R|G|B"` strings; `PrependColorHistory` moves an existing duplicate to index 0 and truncates to `colorhistorylimit`.
- Auto-create default `settings.json` if missing; watch via `<common/SettingsAPI/FileWatcher.h>` with 500 ms self-write suppression and debounced reload onto UI thread.

### Runtime Lifecycle & IPC (`PowerToys.ColorPickerUI.exe`)
1. `DPIAware::EnableDPIAwarenessForThisProcess()` (Per-Monitor V2).
2. Set current directory to executable directory so `Assets\ColorPicker\*` resolves cleanly.
3. Single-instance mutex `Local\PowerToys_ColorPickerUI_InstanceMutex` (exit 0 if already running).
4. Optional first CLI arg `<runner_pid>`: open `SYNCHRONIZE` handle to parent Runner process and exit cleanly if Runner exits.
5. Background wait thread monitors `CommonSharedConstants::SHOW_COLOR_PICKER_SHARED_EVENT` (posts activate message to UI window), `CommonSharedConstants::TERMINATE_COLOR_PICKER_SHARED_EVENT` (posts `WM_CLOSE`), `CommonSharedConstants::COLOR_PICKER_SEND_SETTINGS_TELEMETRY_EVENT` (no-op reset), and optional parent process handle.
6. Stays resident hidden when editor closes; ALWAYS unhooks `WH_MOUSE_LL` / `WH_KEYBOARD_LL` and restores system cursors when picker overlay ends (and in destructor / `WM_DESTROY` / SEH-safe exit path)!

### Live Screen Picker & Zoom Magnifier Overlay (Win32 + Direct2D/DirectWrite + GDI `BitBlt`)
- Floating `WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE` layered/popup Direct2D window positioned near cursor (clamped inside current monitor work area).
- Excluded from screen capture via `SetWindowDisplayAffinity(hwnd, WDA_EXCLUDEFROMCAPTURE)`.
- Active-session-only `WH_MOUSE_LL` + `WH_KEYBOARD_LL` hooks:
  - Captures screen region around `GetCursorPos` via desktop DC `BitBlt` into 32-bit DIB (works across multi-monitor/mixed-DPI).
  - Mouse wheel cycles zoom level across `{1, 2, 4, 8}`: when zoom >= 2, renders crisp nearest-neighbor pixel grid + highlighted center pixel square.
  - Displays live color swatch, formatted string using `copiedcolorrepresentation`, zoom badge, and optional color name when `showcolorname` is true.
  - Left / Middle / Right button-down events are swallowed (`return 1;`) and posted to UI thread to execute `primaryclickaction` / `middleclickaction` / `secondaryclickaction`:
    - `PickColorThenEditor`: copy formatted string to clipboard (`CF_UNICODETEXT` with retry loop), prepend to `colorHistory.json`, close overlay, open Editor with picked color.
    - `PickColorAndClose`: copy to clipboard, prepend to history, close overlay.
    - `Close`: close overlay without copying or modifying history.
  - `Esc` cancels overlay cleanly.
  - If `changecursor == true`, load `Assets\ColorPicker\colorPicker.cur` and apply during active session; ALWAYS restore via `SystemParametersInfoW(SPI_SETCURSORS, 0, nullptr, 0)` on session end!

### Native Windows 11 Color Editor Window (Win32 + Direct2D/DirectWrite + DWM)
- Windows 11 rounded corners (`DWMWA_WINDOW_CORNER_PREFERENCE = DWMWCP_ROUND`) and immersive dark/light title bar (`DWMWA_USE_IMMERSIVE_DARK_MODE`) synced with system theme (`WindowsColors::is_dark_mode()`).
- Closing the Editor hides it (does NOT terminate the resident background process).
- Clean Direct2D UI layout:
  1. **Top bar:** **Pick Color** button (launches live picker session) + **Edit settings.json** button (`ShellExecuteW` open on ColorPicker `settings.json`).
  2. **History strip:** clickable swatches from `colorHistory.json` (right-click removes an item and persists).
  3. **Active color preview + shade strip:** large swatch + color name + 7 clickable darker/lighter shade variations derived from active color (plus clickable RGB or HSL sliders if clean, or simple interactive hue/shade adjustment).
  4. **Enabled formats list:** scrollable/clean rows for every format with `Key == true` in `visiblecolorformats`, showing format label, formatted value string, and clickable **Copy** button with brief `"Copied!"` feedback.

## Verification (Worker)
Compile ONLY your 3 assigned `.vcxproj` files:
```powershell
. .\tools\build\build-common.ps1; Ensure-VsDevEnvironment | Out-Null
msbuild.exe src\modules\colorPicker\ColorPicker\ColorPicker.vcxproj /p:Platform=x64 /p:Configuration=Debug /p:BuildProjectReferences=false /p:SkipLongPathsCheck=true '/p:SolutionDir=E:\Depot\TailoredPowerToys\' /m /nologo '/clp:Summary;ErrorsOnly;WarningsOnly'
msbuild.exe src\modules\colorPicker\ColorPickerUI\ColorPickerUI.vcxproj /p:Platform=x64 /p:Configuration=Debug /p:BuildProjectReferences=false /p:SkipLongPathsCheck=true '/p:SolutionDir=E:\Depot\TailoredPowerToys\' /m /nologo '/clp:Summary;ErrorsOnly;WarningsOnly'
msbuild.exe src\modules\colorPicker\ColorPicker.UnitTests\ColorPicker.UnitTests.vcxproj /p:Platform=x64 /p:Configuration=Debug /p:BuildProjectReferences=false /p:SkipLongPathsCheck=true '/p:SolutionDir=E:\Depot\TailoredPowerToys\' /m /nologo '/clp:Summary;ErrorsOnly;WarningsOnly'
```
Run `vstest.console.exe` on `x64\Debug\tests\ColorPicker\ColorPicker.UnitTests.dll` (must be 100% pass).
Report exact files created/modified, build results (0 errors/0 warnings), test counts, outputs verified (`PowerToys.ColorPicker.dll`, `PowerToys.ColorPickerUI.exe`, `Assets\ColorPicker\colorPicker.cur` & `icon.ico`), and project GUIDs.
