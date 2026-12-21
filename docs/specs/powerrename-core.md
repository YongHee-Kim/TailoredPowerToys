# Spec: PowerRename Core Library, Shell Extensions & Unit Tests (`T8.1`)

## Scope & Constraints
- **Allowed directories ONLY:**
  - `src/modules/powerrename/lib/`
  - `src/modules/powerrename/dll/`
  - `src/modules/powerrename/PowerRenameContextMenu/`
  - `src/modules/powerrename/unittests/`
- **Do NOT modify:** `PowerToys.slnx`, `TASKBOARD.md`, `vcpkg.json`, `docs/`, `src/common/`, `src/runner/`, `src/settings-ui/`, or `src/modules/powerrename/PowerRenameUI/` (except referencing `..\PowerRenameUI\PowerRenameUI.ico` from `.rc`).
- **Branch isolation:** Do **NOT** inspect `main` or git history. Work strictly from files on `tailored` and this spec.
- **Target OS & Arch:** Windows 11 only (`10.0.22000.0` min, `10.0.26100.0` SDK), `x64` and `ARM64` only. Pure native C++23 (`stdcpplatest`, `/W4 /WX`, Code Analysis enabled via `Cpp.Build.props`). Zero C#, zero .NET, zero `.resx`, zero ATL.

## Settings GUI v2 Module Contract (for catalog integration)
- **`enabled` key:** `PowerRename`
- **Module DLL:** `PowerToys.PowerRenameExt.dll` (`DefaultEnabled::Yes`, GPO: `powertoys_gpo::getConfiguredPowerRenameEnabledValue`)
- **Win11 sparse context menu package:** `PowerRenameContextMenuPackage.msix` (`PowerToys.PowerRenameContextMenu.dll`, `ModulePackageDisplayName = L"PowerRenameContextMenu"`)
- **Global hotkeys:** none (File Explorer context menu + standalone executable `PowerToys.PowerRename.exe`)
- **Settings file:** `%LOCALAPPDATA%\Microsoft\PowerToys\PowerRename\power-rename-settings.json`
  - `Enabled` (`bool`, default `true`)
  - `MRUEnabled` (`bool`, default `true`)
  - `PersistState` (`bool`, default `true`)
  - `MaxMRUSize` (`uint32`, default `10`, range `0..20`)
  - `ExtendedContextMenuOnly` (`bool`, default `false`)
  - `ShowIcon` (`bool`, default `true`)
  - `UseBoostLib` (`bool`, default `false`)
- **IPC property keys (`get_config` / `set_config`):**
  - `bool_persist_input`
  - `bool_mru_enabled`
  - `int_max_mru_size`
  - `bool_show_icon_on_menu`
  - `bool_show_extended_menu`
  - `bool_use_boost_lib`

## Required Modernizations (All 4 Projects)

### 1. Projects & Build Configuration
Projects:
1. `src/modules/powerrename/lib/PowerRenameLib.vcxproj` (`StaticLibrary`, GUID `{51920F1F-C28C-4ADF-8660-4238766796C2}`)
2. `src/modules/powerrename/dll/PowerRenameExt.vcxproj` (`DynamicLibrary`, `TargetName=PowerToys.PowerRenameExt`, GUID `{B25AC7A5-FB9F-4789-B392-D5C85E948670}`)
3. `src/modules/powerrename/PowerRenameContextMenu/PowerRenameContextMenu.vcxproj` (`DynamicLibrary`, `TargetName=PowerToys.PowerRenameContextMenu`, GUID `{1dbbb112-4bb1-444b-8ebb-e66555c76ba6}`)
4. `src/modules/powerrename/unittests/PowerRenameLibUnitTests.vcxproj` (`DynamicLibrary`, `ProjectName=PowerRename.UnitTests`, GUID `{2151F984-E006-4A9F-92EF-C6DDE3DC8413}`)

For ALL 4 `.vcxproj` files:
- Ensure `<ItemGroup Label="ProjectConfigurations">` (if present) contains ONLY `Debug|x64`, `Release|x64`, `Debug|ARM64`, `Release|ARM64` (never `Win32`).
- Remove `<WarningLevel>Level3</WarningLevel>` overrides (inherit `Level4` + `/WX` from `Cpp.Build.props`).
- Remove `WIN32;` from `<PreprocessorDefinitions>`.
- Add `/FS` to `<AdditionalOptions>` under `<ClCompile>` (`<AdditionalOptions>/FS %(AdditionalOptions)</AdditionalOptions>`).
- **Drop `WinUI3Apps\` output dir:**
  - Change `<OutDir>` in `PowerRenameLib`, `PowerRenameExt`, and `PowerRenameContextMenu` from `$(RepoRoot)$(Platform)\$(Configuration)\WinUI3Apps\` to `$(RepoRoot)$(Platform)\$(Configuration)\`.
  - In `PowerRenameLibUnitTests.vcxproj`:
    - Remove `<EnableHybridCRT>false</EnableHybridCRT>` so it inherits `Cpp.Build.props` Hybrid CRT (matches `SettingsAPI`/`Themes`/`logger`).
    - Update the `PowerRenameLib.lib` link dependency from `$(OutDir)\..\..\WinUI3Apps\PowerRenameLib.lib` to `$(RepoRoot)$(Platform)\$(Configuration)\PowerRenameLib.lib` (and link `logger.lib` if needed).
    - Keep `OutDir` as `$(RepoRoot)$(Platform)\$(Configuration)\tests\PowerRename\`.
    - Keep the `CopyTestData` `AfterTargets="Build"` target copying `testdata\**\*.*` into `$(OutDir)testdata\%(RecursiveDir)`.

### 2. Zero ATL
- Remove **every** `#include <atlbase.h>`, `<atlcom.h>`, `<atlfile.h>`, `<atlstr.h>` across `lib/`, `dll/`, `PowerRenameContextMenu/`, and `unittests/`.
- Replace:
  - `CComPtr<T>` → `Microsoft::WRL::ComPtr<T>` (`#include <wrl/client.h>`). Note: `ComPtr<T>::operator&()` releases before returning address; use `ptr.Get()` when passing a raw interface pointer and `::CoCreateInstance(..., IID_PPV_ARGS(&ptr))` instead of `ptr.CoCreateInstance(...)`.
  - `CAtlFile` → `wil::unique_handle` (`#include <wil/resource.h>`) with a `WriteAllBytes(HANDLE h, const void* data, size_t bytes)` loop helper (handling partial writes and `DWORD` chunking).
  - `CString` → `std::wstring` (with `std::format` or concatenation).
- Also fix any `lib/Renaming.{h,cpp}` signatures that took `CComPtr<...>&` → `Microsoft::WRL::ComPtr<...>&` (update all call sites in `lib/` and `unittests/`).

### 3. Boost Cleanup (`vcpkg` `boost-regex` replaces NuGet `boost.1.87.0`)
- Remove `boost` (`1.87.0`) from ALL `packages.config` files (`lib/`, `dll/`, `unittests/`).
- Remove ALL `packages\boost.1.87.0\build\boost.targets` imports and `EnsureNuGetPackageBuildImports` `<Error>` checks from `PowerRenameLib.vcxproj`, `PowerRenameExt.vcxproj`, and `PowerRenameLibUnitTests.vcxproj`.
- Add `Microsoft.Windows.ImplementationLibrary` (`1.0.260126.7`) to `packages.config` + include path / `.targets` import in `lib/`, `dll/`, and `unittests/` (already present in `packages/` and in `PowerRenameContextMenu/packages.config`).
- Replace `#include <boost/scope/scope_exit.hpp>` / `boost::scope::make_scope_exit` in `lib/PowerRenameManager.cpp` and `lib/Renaming.cpp` with `wil::scope_exit` (`#include <wil/resource.h>`).
- Keep `#include <boost/regex.hpp>` in `lib/PowerRenameRegEx.cpp` — it resolves automatically via vcpkg `boost-regex` (`vcpkg_installed\x64\x64-windows-static\`). Define `BOOST_REGEX_NO_LIB` only if auto-linking complains; otherwise vcpkg MSBuild integration links the static `boost_regex` library automatically.

### 4. Static Resources (Zero `.resx` / Zero `convert-resx-to-rc.ps1`)
`dll/Resources.resx` and `PowerRenameContextMenu/Resources.resx` have been removed. Remove the `GenerateResourceFiles` `<Target>` calling `convert-resx-to-rc.ps1` and `<None Include="Resources.resx" />` from both `.vcxproj` files.

#### `src/modules/powerrename/dll/`
Replace `PowerRenameExt.base.rc` + `resource.base.h` (delete both after creating replacements) with static UTF-8/UTF-16 clean `PowerRenameExt.rc` + `resource.h`, and update `#include "Generated Files/resource.h"` → `#include "resource.h"` in `dllmain.cpp` / `PowerRenameExt.cpp`:
- Metadata defines:
  - `FILE_DESCRIPTION` = `"PowerToys PowerRenameExt"`
  - `INTERNAL_NAME` = `"PowerToys.PowerRenameExt"`
  - `ORIGINAL_FILENAME` = `"PowerToys.PowerRenameExt.dll"`
- Icon:
  - `IDI_RENAME` (`101`) `ICON "..\PowerRenameUI\PowerRenameUI.ico"`
- `STRINGTABLE` IDs:
  - `IDS_POWERRENAME` (`102`) = `L"Po&werRename"`
  - `IDS_POWERRENAME_APP_NAME` (`103`) = `L"PowerRename"`
  - `IDS_POWERRENAME_CONTEXT_MENU_ENTRY` (`104`) = `L"Rename with Pow&erRename"`
  - `IDS_SETTINGS_DESCRIPTION` (`105`) = `L"A Windows Shell extension for more advanced bulk renaming using search and replace or regular expressions."`
  - `IDS_RESTORE_SEARCH` (`106`) = `L"Restore search, replace and flags values on launch from previous run."`
  - `IDS_ENABLE_AUTO` (`107`) = `L"Enable autocomplete and autosuggest of recently used inputs for search and replace values."`
  - `IDS_MAX_ITEMS` (`108`) = `L"Maximum number of items to show in recently used list for autocomplete dropdown."`
  - `IDS_ICON_CONTEXT_MENU` (`109`) = `L"Show icon on context menu."`
  - `IDS_EXTENDED_MENU_INFO` (`110`) = `L"Only show the PowerRename menu item on the extended context menu (Shift + Right-click)."`
  - `IDS_USE_BOOST_LIB` (`111`) = `L"Use Boost library (provides extended features but may use different regex syntax)."`
  - `IDS_OVERVIEW_LINK` (`112`) = `L"https://aka.ms/PowerToysOverview_PowerRename"`
- Preserve `VERSIONINFO` block referencing `../../../../common/version/version.h`.

#### `src/modules/powerrename/PowerRenameContextMenu/`
Replace `PowerRenameContextMenu.base.rc` + `resource.base.h` (delete both after creating replacements) with static `PowerRenameContextMenu.rc` + `resource.h`, and update `#include "Generated Files/resource.h"` → `#include "resource.h"`:
- Metadata defines:
  - `FILE_DESCRIPTION` = `"PowerToys Rename Context Menu"`
  - `INTERNAL_NAME` = `"PowerToys.PowerRenameContextMenu"`
  - `ORIGINAL_FILENAME` = `"PowerToys.PowerRenameContextMenu.dll"`
- `STRINGTABLE` IDs:
  - `IDS_POWERRENAME_APP_NAME` (`101`) = `L"PowerRename"`
  - `IDS_POWERRENAME_CONTEXT_MENU_ENTRY` (`102`) = `L"Rename with PowerRename"`
- Preserve `VERSIONINFO` block referencing `../../../../common/version/version.h`.

### 5. Pipe, Process Launch & Packaging Hardening
- **`dll/PowerRenameExt.cpp`**:
  - Executable path: `get_module_folderpath(g_hInst) + L"\\PowerToys.PowerRename.exe"`.
  - Wrap `hReadPipe`, `hWritePipe`, `pi.hProcess`, and `pi.hThread` in `wil::unique_handle`.
  - Check `CreateProcessW(...)` return value cleanly (log & return `HRESULT_FROM_WIN32(GetLastError())` on failure).
  - Close `hReadPipe` in the parent process immediately after `CreateProcessW` succeeds (or fails).
  - Use a safe `WriteAllBytes` helper to write UTF-16LE `(path + L"?")` chunks (`std::wstring`), avoiding `CString`/`CAtlFile`.
- **`dll/PowerRenameExt.vcxproj`**:
  - Remove `..\PowerRenameUILib\` from `<AdditionalIncludeDirectories>`.
  - Add `wil` include directory & targets import if not already included.
- **`PowerRenameContextMenu/dllmain.cpp`**:
  - Replace `CAtlFile`/`CString` with `wil::unique_handle` + `WriteAllBytes` + `std::wstring`.
  - Avoid hanging Explorer forever if `RunNonElevatedEx` fails or client never connects: use `FILE_FLAG_OVERLAPPED` on `CreateNamedPipeW` + `OVERLAPPED` `ConnectNamedPipe` waiting on `{stopEvent, ov.hEvent}` (or a 10 s timeout), and check `RunNonElevatedEx` return/failure cleanly (`CancelIoEx` + close pipe on failure/timeout).
  - Ensure `create_pipe_thread` is always joined safely (no detached dangling `this`!).
- **`PowerRenameContextMenu/PowerRenameContextMenu.vcxproj`**:
  - Update `PreBuildEvent` so clean builds never fail:
    ```xml
    <PreBuildEvent>
      <Command>if not exist "$(OutDir)" mkdir "$(OutDir)"
if exist "$(OutDir)PowerRenameContextMenuPackage.msix" del /q "$(OutDir)PowerRenameContextMenuPackage.msix"
MakeAppx.exe pack /d "$(ProjectDir)." /p "$(OutDir)PowerRenameContextMenuPackage.msix" /nv</Command>
    </PreBuildEvent>
    ```
    Note: ensure the `Assets\PowerRename\*` files are copied to `$(OutDir)Assets\PowerRename\` using `<CopyFileToFolders>` (with `<DestinationFolders>$(OutDir)Assets\PowerRename</DestinationFolders>`), mirroring `PowerDisplay.vcxproj`.
  - Also check `AppxManifest.xml`: keep `Executable="PowerRename.exe"` or update if needed — wait, leave `AppxManifest.xml` unchanged except verify `Path="PowerToys.PowerRenameContextMenu.dll"` matches `TargetName` (it already does), and update `MinVersion` to `10.0.22000.0`? Actually leave `AppxManifest.xml` `MinVersion`/`MaxVersionTested` untouched unless `MakeAppx.exe` rejects them (updating `MinVersion` to `10.0.22000.0` is fine too if clean, just don't break `MakeAppx`).
- **Warning / Code Analysis cleanliness (`/W4 /WX`):**
  - Fix any Level-4 warnings or C++ Core Guidelines analysis warnings introduced/exposed when moving from `Level3` to `Level4` + `/WX` across `lib/`, `dll/`, `PowerRenameContextMenu/`, and `unittests/` with minimal, surgical edits.
  - Do NOT suppress warnings globally; fix real issues (unused params, signed/unsigned, uninitialized members, deprecated APIs, `C26xxx` CA warnings).

### 6. Reference Check for `dll/dllmain.cpp`
- Check `dll/dllmain.cpp` `UpdateRegistration` and `UpdateWin11PackageRegistration`: keep both intact (note `package::IsWin11OrGreater()` and `PowerRenameRuntimeRegistration::EnsureRegistered()` already exist in `src/common/utils/`).
- Check `PowerRenameExt.def` and `Source.def`: keep all exports intact (`DllCanUnloadNow`, `DllGetClassObject`, `DllRegisterServer`, `DllUnregisterServer`, `powertoy_create`, `DllGetActivationFactory`, etc.).

## Verification (Worker)
Build ONLY the 4 assigned projects in `x64 Debug` (do NOT touch `PowerToys.slnx` or rebuild `src/common/`):
```powershell
. .\tools\build\build-common.ps1; Ensure-VsDevEnvironment | Out-Null
msbuild.exe src\modules\powerrename\lib\PowerRenameLib.vcxproj /p:Platform=x64 /p:Configuration=Debug /p:BuildProjectReferences=false '/p:SolutionDir=E:\Depot\TailoredPowerToys\' /m /nr:false /nologo '/clp:Summary;ErrorsOnly;WarningsOnly'
msbuild.exe src\modules\powerrename\dll\PowerRenameExt.vcxproj /p:Platform=x64 /p:Configuration=Debug /p:BuildProjectReferences=false '/p:SolutionDir=E:\Depot\TailoredPowerToys\' /m /nr:false /nologo '/clp:Summary;ErrorsOnly;WarningsOnly'
msbuild.exe src\modules\powerrename\PowerRenameContextMenu\PowerRenameContextMenu.vcxproj /p:Platform=x64 /p:Configuration=Debug /p:BuildProjectReferences=false '/p:SolutionDir=E:\Depot\TailoredPowerToys\' /m /nr:false /nologo '/clp:Summary;ErrorsOnly;WarningsOnly'
msbuild.exe src\modules\powerrename\unittests\PowerRenameLibUnitTests.vcxproj /p:Platform=x64 /p:Configuration=Debug /p:BuildProjectReferences=false '/p:SolutionDir=E:\Depot\TailoredPowerToys\' /m /nr:false /nologo '/clp:Summary;ErrorsOnly;WarningsOnly'
```
Then run unit tests (NO `/nologo` flag on `vstest.console.exe`):
```powershell
& "C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\TestWindow\vstest.console.exe" "E:\Depot\TailoredPowerToys\x64\Debug\tests\PowerRename\PowerRename.UnitTests.dll" /Platform:x64
```
All builds must exit `0` with `0 Warning(s)` and `0 Error(s)`.
Also confirm:
- `0` `#include <atl` hits in `lib/`, `dll/`, `PowerRenameContextMenu/`, `unittests/`
- `0` `Win32` platform configs and `0` `WinUI3Apps` references in all 4 `.vcxproj` files
- `0` `.resx` files remain
- `x64\Debug\PowerRenameLib.lib`, `x64\Debug\PowerToys.PowerRenameExt.dll`, `x64\Debug\PowerToys.PowerRenameContextMenu.dll`, `x64\Debug\PowerRenameContextMenuPackage.msix`, and `x64\Debug\tests\PowerRename\PowerRename.UnitTests.dll` all exist.
- Report exact test counts and any failing WIC/codec test names (do NOT delete failing tests silently).
