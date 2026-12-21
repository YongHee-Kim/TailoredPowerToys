# Spec: Native C++ Dear ImGui PowerRename UI (`T8.2`)

## Scope & Constraints
- **Allowed directory ONLY:** `src/modules/powerrename/PowerRenameUI/` (keep existing `PowerRenameUI.ico`).
- **Do NOT modify:** `PowerToys.slnx`, `TASKBOARD.md`, `vcpkg.json`, `docs/`, `src/common/`, `src/runner/`, `src/settings-ui/`, or `src/modules/powerrename/{lib,dll,PowerRenameContextMenu,unittests}/`.
- **Branch isolation:** Do **NOT** inspect `main` or git history. Work strictly from `tailored` files (`PowerRenameLib` headers, `PowerDisplay/` pattern reference if helpful) and this spec.
- **Target OS & Arch:** Windows 11 only (`10.0.22000.0` min, `10.0.26100.0` SDK), `x64` and `ARM64` only. Pure native C++23 (`stdcpplatest`, `/W4 /WX`, Code Analysis enabled via `Cpp.Build.props`). Zero C#, zero .NET, zero XAML, zero ATL.
- **UI Library:** Dear ImGui `1.92.7` via vcpkg (`imgui[win32-binding,dx11-binding]`, already installed in `vcpkg_installed\x64\x64-windows-static\`).

## Project & Configuration
- `src/modules/powerrename/PowerRenameUI/PowerRenameUI.vcxproj`
- GUID: `{7c2e4a10-8b3d-4f5a-9e1c-102938475601}`
- `ConfigurationType`: `Application`, `SubSystem`: `Windows`, `CharacterSet`: `Unicode`
- `TargetName`: `PowerToys.PowerRename`
- `OutDir`: `$(RepoRoot)$(Platform)\$(Configuration)\`
- `IntDir`: `$(Platform)\$(Configuration)\PowerRenameUI\`
- `ProjectConfigurations`: `Debug|x64`, `Release|x64`, `Debug|ARM64`, `Release|ARM64` (no `Win32`).
- Imports: `Microsoft.Windows.CppWinRT.2.0.250303.1`, `Microsoft.Windows.ImplementationLibrary.1.0.260126.7`, `deps\spdlog.props` (matching `src/modules/powerdisplay/PowerDisplay/PowerDisplay.vcxproj` style).
- Include dirs: `$(MSBuildThisFileDirectory);$(MSBuildThisFileDirectory)..\lib;$(MSBuildThisFileDirectory)..\dll;$(RepoRoot)src\;$(RepoRoot)src\common;$(RepoRoot)src\common\inc;$(RepoRoot)src\common\Telemetry;$(RepoRoot)packages\Microsoft.Windows.ImplementationLibrary.1.0.260126.7\include;%(AdditionalIncludeDirectories)`
- `/FS` in `<AdditionalOptions>`.
- `AdditionalLibraryDirectories`: `$(RepoRoot)$(Platform)\$(Configuration)\`
- `AdditionalDependencies`: `PowerRenameLib.lib;logger.lib;SettingsAPI.lib;Themes.lib;Display.lib;Version.lib;d3d11.lib;dxgi.lib;dwmapi.lib;shcore.lib;shlwapi.lib;shell32.lib;windowscodecs.lib;propsys.lib;ole32.lib;oleaut32.lib;comctl32.lib;RuntimeObject.lib;user32.lib;gdi32.lib;advapi32.lib;uxtheme.lib;%(AdditionalDependencies)`
- `ProjectReference`: `PowerRenameLib.vcxproj`, `logger.vcxproj`, `SettingsAPI.vcxproj`, `Themes.vcxproj`, `Display.vcxproj`, `version.vcxproj` (plus `EtwTrace.vcxproj` if `trace.h` links it).
- Files to create in `src/modules/powerrename/PowerRenameUI/`:
  - `PowerRenameUI.vcxproj`
  - `packages.config` (`Microsoft.Windows.CppWinRT` `2.0.250303.1`, `Microsoft.Windows.ImplementationLibrary` `1.0.260126.7`)
  - `pch.h`, `pch.cpp`
  - `resource.h`, `PowerRenameUI.rc` (`IDI_POWERRENAME ICON "PowerRenameUI.ico"` + `VERSIONINFO` referencing `../../../../common/version/version.h`)
  - `PowerRenameUI.manifest` (PerMonitorV2 DPI + Common Controls v6)
  - `main.cpp` (split helpers into header/cpp if cleaner, e.g. `PowerRenameWindow.{h,cpp}` / `PatternCheatsheet.h`)

## Runtime & Architecture

### 1. Startup, COM, GPO & Input Ingestion
- `DPIAware::EnableDPIAwarenessForThisProcess();`
- STA COM: `CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE)` (scoped `CoUninitialize()`).
- Logger: `LoggerHelpers::init_logger(L"PowerRename", L"", LogSettings::powerRenameLoggerName);`
- GPO guard: if `powertoys_gpo::getConfiguredPowerRenameEnabledValue() == powertoys_gpo::gpo_rule_configured_disabled`, log warning and exit `0`.
- Support all 5 launch/input modes cleanly:
  1. **Named pipe arg** (`\\.\pipe\powertoys_powerrenameinput_*`): connect via `CreateFileW` with `WaitNamedPipeW` retry (up to 5 s total deadline); read UTF-16LE `?`-delimited paths cleanly across chunk boundaries (preserve leftover odd byte and partial path fragment between `ReadFile` calls!).
  2. **CLI file/folder args** (`CommandLineToArgvW`, ignoring exe name and any pipe arg): add directly to input paths.
  3. **Inherited `STD_INPUT_HANDLE` pipe** (`hStdin != nullptr && hStdin != INVALID_HANDLE_VALUE && GetFileType(hStdin) == FILE_TYPE_PIPE`): read UTF-16LE `?`-delimited paths cleanly across chunk boundaries (same incremental decoder).
  4. **Standalone empty launch** (no args and non-pipe stdin): open cleanly with empty preview list so users can use `Add Files...`, `Add Folder...`, or drag-and-drop.
  5. **Drag-and-drop** (`DragAcceptFiles(hwnd, TRUE)` / `WM_DROPFILES`): append dropped files/folders (via `DragQueryFileW` + `DragFinish`) and re-enumerate cleanly.
- Remember to keep `GetFiles` deduplicated (case-insensitive) when appending via `Add Files`, `Add Folder`, or `WM_DROPFILES`.

### 2. `PowerRenameLib` Engine Wiring (Zero ATL!)
- Implement `IPowerRenameManagerEvents` using `Microsoft::WRL::RuntimeClass` or hand-written atomic ref-counted `IUnknown` (zero ATL):
  - `OnRegExCompleted(DWORD)` → `PostMessageW(hwnd, WM_APP_REGEX_COMPLETED, 0, 0)`
  - `OnRenameCompleted(bool closeUI)` → `PostMessageW(hwnd, WM_APP_RENAME_COMPLETED, closeUI ? 1 : 0, 0)`
  - Other callbacks return `S_OK`.
  - Background regex worker threads must **never** touch ImGui state or mutate UI collections directly.
- Initialize:
  - `CPowerRenameManager::s_CreateInstance(&manager)`
  - `CPowerRenameItem::s_CreateInstance(nullptr, IID_PPV_ARGS(&itemFactory))` → `manager->PutRenameItemFactory(itemFactory.Get())`
  - `CPowerRenameRegEx::s_CreateInstance(&regEx)` → `manager->PutRenameRegEx(regEx.Get())`
  - `manager->Advise(events.Get(), &cookie)`
  - `manager->Start()`
  - `CPowerRenameMRU::CPowerRenameMRUSearch_CreateInstance(&searchMru)` and `CPowerRenameMRU::CPowerRenameMRUReplace_CreateInstance(&replaceMru)`
- Convert `std::vector<std::wstring>` paths to `IShellItemArray`:
  - `SHParseDisplayName` per existing path + `SHCreateShellItemArrayFromIDLists` (free every `PIDLIST_ABSOLUTE` with `CoTaskMemFree`!).
  - Enumerate via `CPowerRenameEnum::s_CreateInstance(nullptr, manager.Get(), IID_PPV_ARGS(&prEnum))` and `prEnum->Start(enumShellItems.Get())` (obtained from `shellItemArray->BindToHandler(nullptr, BHID_EnumItems, IID_PPV_ARGS(&enumShellItems))`).
- Settings & persistence:
  - Respect `CSettingsInstance().GetPersistState()`:
    - On startup: if true, restore `LastRunSettingsInstance().GetSearchText()` / `GetReplaceText()` and `CSettingsInstance().GetFlags()` (otherwise start with empty search/replace and `EnumerateItems | MetadataSourceEXIF` default flags).
    - Window size: restore initial DIP size via `LastRunSettingsInstance().GetLastWindowSize()` + `CalculateCenteredWindowRect(...)` (clamped sensibly to monitor work area; min logical size e.g. `920 x 560`). On close, persist window size via `PhysicalPixelsToDips` + `LastRunSettingsInstance().UpdateLastWindowSize(...)` if changed and `persistState` is true.
    - On `Rename(closeWindow)`: if `persistState`, save flags (`SetFlags`), search text, and replace text. If `CSettingsInstance().GetMRUEnabled()`, add non-empty search/replace terms via `AddMRUString`.
- Clean shutdown on `WM_DESTROY` / exit:
  - `if (manager && cookie) manager->UnAdvise(cookie);`
  - `if (manager) manager->Shutdown();`
  - Release all COM pointers before `CoUninitialize()`.

### 3. Dear ImGui UI & Win11 Windowing
- Window chrome: Windows 11 rounded corners (`DWMWA_WINDOW_CORNER_PREFERENCE = DWMWCP_ROUND`), dark/light synced with `WindowsColors::is_dark_mode()` + `WM_SETTINGCHANGE`.
- `io.IniFilename = nullptr; io.LogFilename = nullptr;` (never write `imgui.ini`!).
- Font: `C:\Windows\Fonts\segoeui.ttf` scaled to DPI (ImGui default fallback).
- Render loop: D3D11 (hardware with WARP fallback), `Present(1, 0)`, low-CPU `MsgWaitForMultipleObjects` idle loop (wake on Win32 messages, active burst frames after input/regex completion).
- `Esc`: if any ImGui popup is open, let ImGui close the popup first; otherwise post `WM_CLOSE`.
- `Ctrl+Enter`: trigger `Apply` (`Rename(false)`) when enabled.

#### Layout: 2-Pane Split + Footer Bar
- **Left Control Pane (~360 px logical width, scrollable):**
  - **Search for** (`4096`-byte UTF-8 buffer) + MRU history dropdown button (when `MRUEnabled` and list non-empty) + `?` Regex Cheat Sheet popup (clicking an item appends its code into Search):
    - `.` (Any character), `\d` (Digit), `\D` (Non-digit), `\w` (Word character), `\W` (Non-word), `\s` (Whitespace), `\S` (Non-whitespace), `\b` (Word boundary), `^` (Start), `$` (End), `*` (0 or more), `+` (1 or more), `?` (0 or 1), `(abc)` (Capture group), `[abc]` (Character set), `a|b` (Alternation)
  - Live inline warning banner when `UseRegularExpressions` is checked and `!searchTermValid` (from `regEx->GetSearchTermValid(&valid)`).
  - **Replace with** (`4096`-byte UTF-8 buffer) + MRU history dropdown button + `?` Replace Cheat Sheet popup with **4 tabs** (clicking inserts into Replace):
    - **Date/Time:** `$YYYY`, `$YY`, `$Y`, `$MMMM`, `$MMM`, `$MM`, `$M`, `$DDDD`, `$DDD`, `$DD`, `$D`, `$HH`, `$H`, `$TT`, `$tt`, `$hh`, `$h`, `$mm`, `$m`, `$ss`, `$s`, `$fff`, `$ff`, `$f`
    - **Counter:** `${}`, `${start=10}`, `${increment=5}`, `${padding=8}`, `${increment=3,padding=4,start=900}`
    - **Random:** `${rstringalnum=9}`, `${rstringalpha=13}`, `${rstringdigit=36}`, `${ruuidv4}`
    - **Metadata:** populated dynamically from `PowerRenameLib::MetadataPatternExtractor::GetSupportedPatterns(currentMetadataType)` (EXIF or XMP)
  - Checkboxes:
    - `Use regular expressions` (`UseRegularExpressions`)
    - `Match all occurrences` (`MatchAllOccurrences`)
    - `Case sensitive` (`CaseSensitive`)
  - **Apply to** combo: `Filename + extension`, `Filename only` (`NameOnly`), `Extension only` (`ExtensionOnly`)
  - **Include** toggles: `Files` (`!ExcludeFiles`), `Folders` (`!ExcludeFolders`), `Subfolders` (`!ExcludeSubfolders`)
  - **Text formatting** (mutually exclusive toggle buttons; clicking active button clears all casing flags):
    - `aa` (`Lowercase`), `AA` (`Uppercase`), `Aa` (`TitleCase`), `Aa Aa` (`Capitalized`), `Aa.` (`SentenceCase`)
  - Additional options:
    - `Enumerate items` (`EnumerateItems`)
    - `Randomize items` (`RandomizeItems`)
  - **File time** combo: `Creation` (`CreationTime`), `Modified` (`ModificationTime`), `Accessed` (`AccessTime`)
  - **Metadata source** combo: `EXIF` (`MetadataSourceEXIF`), `XMP` (`MetadataSourceXMP`)
- **Right Preview Pane (`*` width, full height above footer):**
  - Header row:
    - Select All checkbox (`[x]`, toggles all visible/items via `PutSelected`)
    - `Original (<total>)` and `Renamed (<renamingCount>)`
    - Filter toggle button: `Show All` vs `Only Renamed` (toggles `PowerRenameFilters::None` ↔ `ShouldRename` via `manager->SwitchFilter(0)`)
  - Scrollable `ImGui::BeginTable("PreviewTable", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY)`:
    - Use **`ImGuiListClipper`** over `manager->GetVisibleItemCount()` so large directories stay responsive!
    - Column 0 (`Original`): depth indent (`depth * 14 * scale`), per-row checkbox (`PutSelected`), `[DIR]` or `[FILE]` badge, original name.
    - Column 1 (`Renamed`): new name (accent color when status == `ShouldRename`; muted when unchanged; warning/error color + hover tooltip explaining `ItemNameTooLong`, `ItemNameInvalidChar`, `ItemNameAlreadyExists`, `ItemUnavailable`).
- **Bottom Footer Bar:**
  - Left side: `Add Files...` (`IFileOpenDialog` multi-select), `Add Folder...` (`IFileOpenDialog` `FOS_PICKFOLDERS`), `Clear`, `Settings` (launches `PowerToys.exe --open-settings=PowerRename` from same exe folder).
  - Right side: `Apply` (`Rename(false)`), `Apply & Close` (`Rename(true)`) — both disabled when `renamingCount == 0` or (`UseRegularExpressions && !searchTermValid`).

## Verification (Worker)
Build ONLY `PowerRenameUI.vcxproj` in `x64 Debug` (do NOT modify `PowerToys.slnx` or rebuild `PowerRenameLib` / `src/common/`):
```powershell
. .\tools\build\build-common.ps1; Ensure-VsDevEnvironment | Out-Null
msbuild.exe src\modules\powerrename\PowerRenameUI\PowerRenameUI.vcxproj /p:Platform=x64 /p:Configuration=Debug /p:BuildProjectReferences=false '/p:SolutionDir=E:\Depot\TailoredPowerToys\' /m /nr:false /nologo '/clp:Summary;ErrorsOnly;WarningsOnly'
```
Confirm:
- Exit `0`, `0 Warning(s)`, `0 Error(s)`
- `x64\Debug\PowerToys.PowerRename.exe` exists and report its exact byte size
- `0` `#include <atl` hits and `0` `Win32` platform configs in `PowerRenameUI/`
- Report exact created files.
