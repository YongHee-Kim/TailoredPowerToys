# Spec: Runner `WM_COPYDATA` JSON IPC Channel (`TS.7`)

## Scope & Constraints
- **Allowed directory ONLY:** `src/runner/` (including `src/runner/UnitTests/`).
- **Do NOT modify:** `PowerToys.slnx`, `TASKBOARD.md`, `vcpkg.json`, `docs/`, `src/common/`, `src/settings-ui/`, or any module directory.
- **Branch isolation:** Do **NOT** inspect `main` or git history. Work strictly from files on `tailored` and this spec.
- **Target OS & Arch:** Windows 11 only (`10.0.22000.0` min, `10.0.26100.0` SDK), `x64` and `ARM64` only. Pure native C++23 (`stdcpplatest`, `/W4 /WX`, Code Analysis enabled). Zero C#, zero .NET, zero ATL.
- Do **NOT** call `ChangeWindowMessageFilterEx` or weaken UIPI.

## Design

### 1. New Pure / Testable Helper: `src/runner/settings_ipc_copydata.h` & `settings_ipc_copydata.cpp`
Constants:
```cpp
namespace SettingsIpcCopyData
{
    inline constexpr ULONG_PTR kMagic = 0x54505431ULL; // 'TPT1'
    inline constexpr DWORD kMaxBytes = 1024U * 1024U;  // 1 MiB
    inline constexpr wchar_t kAllowedExeName[] = L"PowerToys.Settings.exe";
}
```
Validation API (pure path + buffer validation so unit tests run deterministically without spawning fake processes):
- `bool IsAllowedSenderImagePath(std::wstring_view senderImagePath, std::wstring_view runnerDirectory) noexcept;`
  - Normalizes both paths (replace `/` → `\`, trim trailing `\`, normalize via `std::filesystem::path::lexically_normal()`).
  - Verifies case-insensitively (`_wcsicmp`) that `senderImagePath` equals `<normalizedRunnerDir>\PowerToys.Settings.exe`.
  - Rejects empty paths, relative paths, sibling directories, `..` traversal resolving elsewhere, and wrong filenames.
- `bool TryExtractCopyDataPayload(const COPYDATASTRUCT* cds, std::wstring& outPayload) noexcept;`
  - Rejects `cds == nullptr`, `cds->dwData != kMagic`, `cds->lpData == nullptr`, `cds->cbData == 0`, `cds->cbData > kMaxBytes`, `(cds->cbData % sizeof(wchar_t)) != 0`.
  - Copies UTF-16 code units safely into `std::wstring`.
  - Strips a single trailing NUL (`L'\0'`) if present.
  - Rejects empty result or any remaining embedded NUL (`find(L'\0') != npos`).
- `bool IsAuthorizedSettingsSender(HWND senderHwnd, const std::wstring& runnerDirectory) noexcept;`
  - Rejects `senderHwnd == nullptr`.
  - Calls `GetWindowThreadProcessId(senderHwnd, &senderPid)`; rejects `senderPid == 0`.
  - Opens process with `OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, senderPid)` (wrapped in `wil::unique_handle` or `CloseHandle`).
  - Queries full image name via `QueryFullProcessImageNameW`.
  - Returns `IsAllowedSenderImagePath(imagePath, runnerDirectory)`.

### 2. Wire `WM_COPYDATA` in `src/runner/tray_icon.cpp`
- Expose `void receive_json_send_to_main_thread(const std::wstring& msg);` (already defined in `src/runner/settings_window.cpp` — declare it cleanly in `settings_window.h`!).
- Add `settings_ipc_copydata.{h,cpp}` to `src/runner/runner.vcxproj` and `src/runner/UnitTests/UnitTests-Runner.vcxproj` (`PrecompiledHeader=NotUsing` if needed, or include `pch.h` matching `runner.vcxproj` — match existing `src/runner/` helper conventions!).
- In `tray_icon_window_proc` (`src/runner/tray_icon.cpp`):
  ```cpp
  case WM_COPYDATA:
  {
      const HWND senderHwnd = reinterpret_cast<HWND>(wparam);
      const auto* cds = reinterpret_cast<const COPYDATASTRUCT*>(lparam);
      std::wstring payload;
      if (!SettingsIpcCopyData::TryExtractCopyDataPayload(cds, payload))
      {
          return FALSE;
      }
      if (!SettingsIpcCopyData::IsAuthorizedSettingsSender(senderHwnd, get_module_folderpath()))
      {
          Logger::warn(L"Rejected WM_COPYDATA from unauthorized sender");
          return FALSE;
      }
      receive_json_send_to_main_thread(payload);
      return TRUE;
  }
  ```
- Keep `dispatch_received_json` in `settings_window.cpp` working as-is (it already handles `"powertoys"` and `"module_status"` and calls `set_config` + `remove_hotkey_records` + `update_hotkeys` + `UpdateHotkeyEx`).

### 3. Unit Tests (`src/runner/UnitTests/SettingsCopyDataTests.cpp`)
Wire into `UnitTests-Runner.vcxproj` (and `.filters` if present) and test:
- Valid magic, valid UTF-16 JSON (with and without trailing NUL) → accepted & exact payload returned.
- Wrong `dwData` magic → rejected.
- Null `cds`, null `lpData`, zero `cbData`, odd `cbData`, `cbData > 1 MiB` → rejected.
- Empty string / single NUL / embedded NUL → rejected.
- `IsAllowedSenderImagePath`:
  - Exact `<runnerDir>\PowerToys.Settings.exe` (different case, trailing slash on `runnerDir`, forward slashes) → accepted.
  - Different exe name (`notepad.exe`, `PowerToys.Settings2.exe`) → rejected.
  - Sibling directory (`C:\Other\PowerToys.Settings.exe`) → rejected.
  - Path traversal (`<runnerDir>\..\Other\PowerToys.Settings.exe`) → rejected.
  - Relative / empty paths → rejected.

## Verification (Worker)
Build ONLY `runner.vcxproj` and `UnitTests-Runner.vcxproj` in `x64 Debug`:
```powershell
. .\tools\build\build-common.ps1; Ensure-VsDevEnvironment | Out-Null
msbuild.exe src\runner\runner.vcxproj /p:Platform=x64 /p:Configuration=Debug /p:BuildProjectReferences=false '/p:SolutionDir=E:\Depot\TailoredPowerToys\' /m /nr:false /nologo '/clp:Summary;ErrorsOnly;WarningsOnly'
msbuild.exe src\runner\UnitTests\UnitTests-Runner.vcxproj /p:Platform=x64 /p:Configuration=Debug /p:BuildProjectReferences=false '/p:SolutionDir=E:\Depot\TailoredPowerToys\' /m /nr:false /nologo '/clp:Summary;ErrorsOnly;WarningsOnly'
& "C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\TestWindow\vstest.console.exe" "E:\Depot\TailoredPowerToys\artifacts\bin\x64\Debug\tests\Runner\Runner.UnitTests.dll" /Platform:x64
```
Confirm `0` warnings, `0` errors on both builds, and 100% pass on all new `SettingsCopyDataTests` (only the 2 pre-existing `SettingsCliTests` ACL failures are allowed in `Runner.UnitTests.dll`). Report exact modified/created files, build summary, and test counts.
