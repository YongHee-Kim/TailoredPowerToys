# Spec: Native C++ Dear ImGui Settings GUI (`TS.1`)

> **Superseded.** This is the first version of the settings window. The current design is in [settings-gui-v2-ui.md](settings-gui-v2-ui.md).

## Scope & Constraints
- **Allowed directory:** `src/settings-ui/` only.
- **Do NOT modify:** `PowerToys.slnx`, `TASKBOARD.md`, `docs/`, `vcpkg.json`, `NOTICE.md`, `src/common/`, `src/runner/`, or any module directory.
- **Target OS & Arch:** Windows 11 only (`10.0.22000.0` min, `10.0.26100.0` SDK), `x64` and `ARM64` only. No `Win32` configs, no Win10 shims, no x86/x64-only intrinsics/asm, clean 64-bit casts (`INT_PTR`/`LONG_PTR`/`LPARAM`).
- **Pure native C++23 (`stdcpplatest`, `/W4 /WX`).** Zero C#, zero .NET.
- **UI Library:** Dear ImGui via vcpkg (`imgui[win32-binding,dx11-binding]`), already pre-installed into `artifacts\vcpkg\x64\x64-windows-static\` (`<imgui.h>`, `<imgui_impl_win32.h>`, `<imgui_impl_dx11.h>`, auto-included and auto-linked by `Cpp.Build.props` / `vcpkg.targets`).

## Projects & GUIDs

### 1. `src/settings-ui/SettingsUI/SettingsUI.vcxproj`
- GUID: `{e5b80b26-cf71-4a5e-9296-1b7f0e8d2054}`
- `ConfigurationType`: `Application`, `SubSystem`: `Windows`, `TargetName`: `PowerToys.Settings`
- `OutDir`: `$(BinRoot)`
- `x64` and `ARM64` only (inherits `Cpp.Build.props` / `v145`).
- References:
  - `$(RepoRoot)src\common\logger\logger.vcxproj` (`{d9b8fc84-322a-4f9f-bbb9-20915c47ddfd}`)
  - `$(RepoRoot)src\common\SettingsAPI\SettingsAPI.vcxproj` (`{6955446d-23f7-4023-9bb3-8657f904af99}`)
  - `$(RepoRoot)src\common\Themes\Themes.vcxproj` (`{98537082-0fdb-40de-abd8-0dc5a4269bab}`)
  - `$(RepoRoot)src\common\version\version.vcxproj` (`{cc6e41ac-8174-4e8a-8d22-85dd7f4851df}`)
- Imports: `deps\spdlog.props`, `packages\Microsoft.Windows.CppWinRT.2.0.250303.1`, `packages\Microsoft.Windows.ImplementationLibrary.1.0.260126.7` (with matching `packages.config`).
- Link: `d3d11.lib;dxgi.lib;dwmapi.lib;shell32.lib;shlwapi.lib;user32.lib;gdi32.lib;uxtheme.lib;ole32.lib`.

### 2. `src/settings-ui/SettingsUI.UnitTests/SettingsUI.UnitTests.vcxproj`
- GUID: `{f6c91c37-d082-4b6f-a3a7-2c801f9e3165}`
- `NativeUnitTestProject` (follow `src/runner/UnitTests/UnitTests-Runner.vcxproj` style).
- `OutDir`: `$(BinRoot)tests\SettingsUI\`
- `TargetName`: `SettingsUI.UnitTests`
- Compiles shared pure logic (`..\SettingsUI\SettingsModel.cpp` with `PrecompiledHeader=NotUsing`).

## Pure Logic (`SettingsModel.h` / `SettingsModel.cpp`)
No WinRT/COM apartment dependency; strict RFC-8259 JSON parser/serializer that preserves ALL unrelated top-level keys and ALL other entries inside `"enabled"`.

- Constants:
  - `constexpr int kGridRows = 5;`
  - `constexpr int kGridCols = 5;`
  - `constexpr int kGridSlotCount = 25;`
  - `constexpr wchar_t kSettingsWindowClassName[] = L"PowerToys_ImGui_SettingsWindow";`
  - `constexpr wchar_t kRunnerTrayWindowClassName[] = L"PToyTrayIconWindow";`
  - `constexpr UINT kRunnerCmdClosePowerToys = 40001;`
  - `constexpr UINT kRunnerCmdReloadSettings = 40008;`
- Structs:
  ```cpp
  struct ModuleSlotInfo
  {
      bool occupied = false;
      std::wstring displayName;
      std::wstring settingsKey;
      std::wstring dllFileName;
      bool enabled = true;
      bool built = false;
  };
  ```
- Exact 25-slot catalog (`BuildDefaultGridSlots()`):
  | Slot | Display Name | `settings.json` `enabled` Key | DLL File Name |
  | --- | --- | --- | --- |
  | 0 | `Always On Top` | `AlwaysOnTop` | `PowerToys.AlwaysOnTopModuleInterface.dll` |
  | 1 | `Grab And Move` | `GrabAndMove` | `PowerToys.GrabAndMoveModuleInterface.dll` |
  | 2 | `Shortcut Guide` | `Shortcut Guide` | `PowerToys.ShortcutGuideModuleInterface.dll` |
  | 3 | `Awake` | `Awake` | `PowerToys.AwakeModuleInterface.dll` |
  | 4 | `Color Picker` | `ColorPicker` | `PowerToys.ColorPicker.dll` |
  | 5 | `File Explorer Add-ons` | `File Explorer` | `PowerToys.powerpreview.dll` |
  | 6 | `Power Display` | `PowerDisplay` | `PowerToys.PowerDisplayModuleInterface.dll` |
  | 7 | `Mouse Without Borders` | `MouseWithoutBorders` | `PowerToys.MouseWithoutBordersModuleInterface.dll` |
  | 8–24 | *(empty placeholder slot)* | `""` | `""` |
- Functions:
  - `void ApplyEnabledStatesFromJson(std::array<ModuleSlotInfo, kGridSlotCount>& slots, std::string_view utf8Json);`
    - Missing file / empty / malformed JSON / missing `"enabled"` / missing module key -> default `enabled = true` (matches Runner's `DefaultEnabled::Yes`).
  - `std::string ToggleModuleInJson(std::string_view existingUtf8Json, std::wstring_view settingsKey, bool newEnabledValue);`
    - Parses existing JSON (if empty/malformed/non-object, starts from `{}`).
    - Ensures `"enabled"` is an object, sets `enabled[settingsKey] = newEnabledValue`, preserves ALL other top-level keys (with full JSON value fidelity: strings, numbers, bools, nulls, arrays, nested objects) and ALL other module keys in `"enabled"`.
    - Returns pretty-printed UTF-8 JSON (no BOM, `\n` or `\r\n`, trailing newline).
  - `void RefreshBuiltStatus(std::array<ModuleSlotInfo, kGridSlotCount>& slots, const std::wstring& exeDirectory);`
  - `bool ReadFileUtf8(const std::wstring& path, std::string& outUtf8);`
  - `bool WriteFileUtf8Atomic(const std::wstring& path, std::string_view utf8Content);` (`.tmp` + `FlushFileBuffers` + `MoveFileExW(..., MOVEFILE_REPLACE_EXISTING)`).

## Win32 + DX11 + Dear ImGui UI (`PowerToys.Settings.exe`)
1. **DPI & Single Instance:**
   - Per-Monitor V2 DPI awareness (`DPIAware::EnableDPIAwarenessForThisProcess()`).
   - Single-instance mutex `Local\PowerToys_SettingsUI_InstanceMutex`: if already running, find `kSettingsWindowClassName`, restore if minimized (`SW_RESTORE`), `SetForegroundWindow`, exit `0`.
   - Window class: `L"PowerToys_ImGui_SettingsWindow"`, title: `L"PowerToys Settings"`, default size ~`960x640` (DPI-scaled), min size ~`640x420`.
2. **Lifecycle & Runner Integration:**
   - Optional CLI flag `--pid <DWORD>`: open `SYNCHRONIZE` handle to Runner process and exit cleanly if Runner terminates.
   - Monitor `CommonSharedConstants::TERMINATE_SETTINGS_SHARED_EVENT` on a wait thread; on signal, post `WM_CLOSE` to main window.
   - `FileWatcher` on `%LOCALAPPDATA%\TailoredPowerToys\settings.json` with 500 ms atomic self-write suppression and 150 ms debounced reload onto the UI thread.
   - Windows 11 rounded corners (`DWMWA_WINDOW_CORNER_PREFERENCE = DWMWCP_ROUND`) and immersive dark/light titlebar (`DWMWA_USE_IMMERSIVE_DARK_MODE`) synced with `WindowsColors::is_dark_mode()` + `WM_SETTINGCHANGE`, plus matching ImGui Dark/Light theme styling.
   - Load `C:\Windows\Fonts\segoeui.ttf` scaled to monitor DPI (with ImGui default font fallback).
   - DX11 device + swapchain with clean `WM_SIZE` resize handling, `Present(1, 0)` VSync, and low-CPU idle throttling (`MsgWaitForMultipleObjects` / sleep when minimized or no recent input/events so idle CPU stays near 0%).
   - Clean shutdown order: stop `FileWatcher` + wait thread, `ImGui_ImplDX11_Shutdown()`, `ImGui_ImplWin32_Shutdown()`, `ImGui::DestroyContext()`, release RTV / swapchain / DX11 context / device, destroy window.
3. **Exact Menu Bar (ONLY `"Main"` and `"About"`):**
   - **`Main`**:
     - `Open settings.json` — creates parent dir + default `settings.json` if missing, opens via `ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL)`.
     - `Close PowerToys` — finds `PToyTrayIconWindow`, posts `WM_COMMAND` with `wParam = 40001` (`ID_CLOSE_MENU_COMMAND`), then posts `WM_CLOSE` to Settings window.
   - **`About`**:
     - `About` — sets flag to open centered ImGui modal popup `"About Tailored PowerToys"` displaying:
       - Product name & version (`get_product_version()`).
       - Target: `Windows 11 (x64 / ARM64) — Pure Native C++`.
       - Built modules count (`X / 8 built`).
       - `Dear ImGui <ImGui::GetVersion()> (https://github.com/ocornut/imgui)`.
       - `Close` button.
4. **Exact Body Layout:**
   - Full-viewport borderless root ImGui window (`ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_MenuBar`).
   - **Left Panel:** `ImGui::BeginChild("LeftPanel", ImVec2(leftWidth, 0), ImGuiChildFlags_Borders)` — completely **empty** (width ~24% of viewport, clamped `[180, 280]` scaled by DPI).
   - `ImGui::SameLine();`
   - **Right Panel:** `ImGui::BeginChild("RightGridPanel", ImVec2(0, 0), ImGuiChildFlags_Borders)` — a **5×5 grid of 25 identical-size cells**:
     - `const float spacing = style.ItemSpacing.x;`
     - `const float cellW = std::max(1.0f, std::floor((avail.x - spacing * 4.0f) / 5.0f));`
     - `const float cellH = std::max(1.0f, std::floor((avail.y - spacing * 4.0f) / 5.0f));`
     - Use the exact same `ImVec2(cellW, cellH)` for EVERY cell `0..24` (`row = i / 5`, `col = i % 5`).
     - **Occupied cells (`0..7`):** Clickable custom-styled button/tile showing:
       - Wrapped/centered display name
       - Clear status badge: **ON** (distinct accent tint) / **OFF** (muted neutral)
       - Subtle `"Not built"` caption if `!slot.built`
       - On click: flip `slot.enabled`, read latest `settings.json` (so concurrent external edits aren't lost), call `ToggleModuleInJson(...)`, mark self-write, call `WriteFileUtf8Atomic(...)`, mark self-write, and post `PostMessageW(FindWindowW(L"PToyTrayIconWindow", nullptr), WM_COMMAND, 40008, 0)` to trigger immediate live reload in Runner!
     - **Empty cells (`8..24`):** Identical-size `ImVec2(cellW, cellH)` subtle placeholder tiles (non-interactive, matching visual grid borders).
   - Note: Disable `io.IniFilename = nullptr;` so ImGui does not drop `imgui.ini` files into the build directory.

## Unit Tests (`SettingsUI.UnitTests`)
- Verify `kGridRows == 5`, `kGridCols == 5`, `kGridSlotCount == 25`.
- Verify exact 8 occupied slots (names, keys, DLL names) and slots 8–24 unoccupied.
- Verify `ApplyEnabledStatesFromJson` handles missing/empty/malformed JSON (defaults all to `true`), partial `"enabled"`, and explicit `true`/`false`.
- Verify `ToggleModuleInJson` toggles only the requested module key, preserves all other top-level fields (strings, numbers, bools, arrays, nested objects) and all other module keys, handles missing/empty/malformed input cleanly, and preserves `Shortcut Guide` / `File Explorer` keys with spaces.
- Verify `WriteFileUtf8Atomic` + `ReadFileUtf8` round-trip (Unicode + cleanup of `.tmp`).

## Verification (Worker)
Compile ONLY your 2 assigned `.vcxproj` files:
```powershell
. .\tools\build\build-common.ps1; Ensure-VsDevEnvironment | Out-Null
msbuild.exe src\settings-ui\SettingsUI\SettingsUI.vcxproj /p:Platform=x64 /p:Configuration=Debug /p:BuildProjectReferences=false /p:SkipLongPathsCheck=true '/p:SolutionDir=E:\Depot\TailoredPowerToys\' /m /nologo '/clp:Summary;ErrorsOnly;WarningsOnly'
msbuild.exe src\settings-ui\SettingsUI.UnitTests\SettingsUI.UnitTests.vcxproj /p:Platform=x64 /p:Configuration=Debug /p:BuildProjectReferences=false /p:SkipLongPathsCheck=true '/p:SolutionDir=E:\Depot\TailoredPowerToys\' /m /nologo '/clp:Summary;ErrorsOnly;WarningsOnly'
```
Run `vstest.console.exe` on `artifacts\bin\x64\Debug\tests\SettingsUI\SettingsUI.UnitTests.dll` (must be 100% pass).
Report exact created/modified files, build results (0 errors/0 warnings), test counts, outputs verified, and project GUIDs.
