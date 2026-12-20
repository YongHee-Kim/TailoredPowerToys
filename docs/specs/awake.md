# Spec: Native C++ Awake (`T2.1`)

## Scope & Constraints
- **Allowed directory:** `src/modules/awake/` only.
- **Do NOT modify:** `PowerToys.slnx`, `TASKBOARD.md`, `docs/`, `src/common/`, `src/runner/`, or other modules.
- **Target OS & Arch:** Windows 11 only (`10.0.22000.0` min, `10.0.26100.0` SDK), `x64` and `ARM64` only. No `Win32` configs, no Win10 shims, no x86/x64-only intrinsics/asm, clean 64-bit casts (`INT_PTR`/`LONG_PTR`/`LPARAM`).
- **Pure native C++23 (`stdcpplatest`, `/W4 /WX`).** Zero C#, zero .NET, zero third-party packages beyond what is already in `packages/` and `vcpkg_installed/`.

## Projects & GUIDs

### 1. `src/modules/awake/AwakeModuleInterface/AwakeModuleInterface.vcxproj`
- Existing GUID: `{5e7360a8-d048-4ed3-8f09-0bfd64c5529a}`
- Output: `$(RepoRoot)$(Platform)\$(Configuration)\PowerToys.AwakeModuleInterface.dll`
- Ensure NO `Win32` configs, NO `SpectreMitigation`, NO stale VS15/16 toolsets.
- Fix lifecycle/handle bugs in `dllmain.cpp`:
  - Initialize `PROCESS_INFORMATION p_info = {};` and handle null `p_info.hProcess` safely in `is_process_running()`.
  - Prevent double launch in `enable()` if `is_process_running()` is already true.
  - Close `p_info.hThread` immediately after `CreateProcess` succeeds (and zero `p_info` after closing `hProcess`).
  - Pass `L"--use-pt-config --pid " + std::to_wstring(GetCurrentProcessId())` to `PowerToys.Awake.exe` (same directory, `bInheritHandles = FALSE`).
  - In `disable()`: signal `CommonSharedConstants::AWAKE_EXIT_EVENT`, wait up to 2000 ms for `p_info.hProcess` to exit cleanly, fall back to `TerminateProcess(p_info.hProcess, 1)` only if still running, then close handles and reset `p_info = {}`.
  - In `destroy()`: call `disable()` before `delete this;`.
  - Keep `get_key()` returning `AwakeConstants::ModuleKey` (`L"Awake"`), `gpo_policy_enabled_configuration()` returning `powertoys_gpo::getConfiguredAwakeEnabledValue()`, and `set_config()` persisting JSON cleanly.

### 2. `src/modules/awake/Awake/Awake.vcxproj`
- New GUID: `{a1f4c7e2-8b3d-4c1a-9e52-7d3b6a4f8c10}`
- `ConfigurationType`: `Application`, `SubSystem`: `Windows`, `TargetName`: `PowerToys.Awake`
- `OutDir`: `$(RepoRoot)$(Platform)\$(Configuration)\`
- `x64` and `ARM64` only (inherits `Cpp.Build.props` / `v145`).
- References: `$(RepoRoot)src\common\logger\logger.vcxproj` (`{d9b8fc84-322a-4f9f-bbb9-20915c47ddfd}`), `$(RepoRoot)src\common\SettingsAPI\SettingsAPI.vcxproj` (`{6955446d-23f7-4023-9bb3-8657f904af99}`).
- Imports: `deps\spdlog.props`, `packages\Microsoft.Windows.CppWinRT.2.0.250303.1`, `packages\Microsoft.Windows.ImplementationLibrary.1.0.260126.7` (with matching `packages.config`).
- Link: `wtsapi32.lib`, `shell32.lib`, `shlwapi.lib`, `user32.lib`, `advapi32.lib`.
- Assets: `CopyFileToFolders` all 7 icons from `Assets\Awake\` (`Awake.ico`, `disabled.ico`, `expirable.ico`, `indefinite.ico`, `normal.ico`, `scheduled.ico`, `timed.ico`) to `$(OutDir)\Assets\Awake\`.
- Note: Use `<PrecompiledHeader>Use</PrecompiledHeader>` with `pch.h`/`pch.cpp` (or `NotUsing` for shared pure-logic source compiled by unit tests if cleaner).

### 3. `src/modules/awake/Awake.UnitTests/Awake.UnitTests.vcxproj`
- New GUID: `{b2e5d8f3-9c4e-4d2b-af63-8e4c7b5a9d21}`
- `NativeUnitTestProject` (follow `src/runner/UnitTests/UnitTests-Runner.vcxproj` style).
- `OutDir`: `$(RepoRoot)$(Platform)\$(Configuration)\tests\Awake\`
- `TargetName`: `Awake.UnitTests`
- Compiles shared pure logic (`AwakeLogic.h` / `AwakeLogic.cpp`) and tests:
  - `ComputeAwakeState` across PASSIVE/active, `keepDisplayOn`, `isScreenLocked`, `allowDisplayOffWhileLocked`.
  - Settings JSON parsing: missing/empty/malformed JSON defaults, int mode (`0`–`3`), case-insensitive string mode (`"PASSIVE"`, `"INDEFINITE"`, `"TIMED"`, `"EXPIRABLE"`), `customTrayTimes`, negative/invalid bounds handling.
  - Settings JSON serialization (canonical int mode `0`–`3`, exact upstream keys).
  - ISO-8601 expiration parsing (UTC `Z`, `+hh:mm`/`-hh:mm` offsets, naive local/fallback) and remaining-seconds calculation (including already-expired timestamps).
  - CLI argument parsing (`--use-pt-config`, `--pid`/`-p`, `--display-on`/`-d`, `--time-limit`/`-t`, `--expire-at`/`-e`, invalid/missing values).
  - Default tray times fallback vs custom tray times.

## Functional Design

### Pure Logic (`AwakeLogic.h` / `AwakeLogic.cpp`)
- `enum class AwakeMode : int { PASSIVE = 0, INDEFINITE = 1, TIMED = 2, EXPIRABLE = 3 };`
- `struct AwakeSettings`:
  - `bool keepDisplayOn = false;`
  - `bool allowDisplayOffWhileLocked = true;`
  - `AwakeMode mode = AwakeMode::PASSIVE;`
  - `uint32_t intervalHours = 0;`
  - `uint32_t intervalMinutes = 1;`
  - `std::wstring expirationDateTime;` (ISO-8601 string, default current UTC time)
  - `std::vector<std::pair<std::wstring, uint32_t>> customTrayTimes;` (label -> seconds; preserve order or sorted clearly)
- `EXECUTION_STATE ComputeAwakeState(AwakeMode mode, bool keepDisplayOn, bool isScreenLocked, bool allowDisplayOffWhileLocked);`
  - `PASSIVE` -> `ES_CONTINUOUS`
  - Active -> `keepDisplayOn && !(isScreenLocked && allowDisplayOffWhileLocked)` ? `(ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED)` : `(ES_CONTINUOUS | ES_SYSTEM_REQUIRED)`
- `AwakeSettings ParseAwakeSettingsJson(const std::wstring& jsonText);`
- `std::wstring SerializeAwakeSettingsJson(const AwakeSettings& settings);`
- `std::optional<int64_t> ParseIso8601ToUnixSeconds(std::wstring_view text);` (supports `YYYY-MM-DDTHH:MM:SS`, fractional seconds, `Z`, `±HH:MM` offsets)
- `std::wstring FormatUnixSecondsToIso8601Utc(int64_t unixSeconds);`
- `std::vector<std::pair<std::wstring, uint32_t>> GetEffectiveTrayTimes(const AwakeSettings& settings);`
  - Returns `settings.customTrayTimes` if non-empty (filtering out entries with `seconds == 0`), else `{ {L"30 minutes", 1800}, {L"1 hour", 3600}, {L"2 hours", 7200} }`.
- `struct AwakeCliOptions { bool usePtConfig = false; DWORD pid = 0; bool displayOn = false; uint32_t timeLimitSeconds = 0; std::wstring expireAt; bool parseError = false; std::wstring errorMessage; };`
- `AwakeCliOptions ParseCommandLine(int argc, const wchar_t* const* argv);`

### Settings JSON Schema (`%LOCALAPPDATA%\Microsoft\PowerToys\Awake\settings.json`)
```json
{
  "name": "Awake",
  "version": "1.0",
  "properties": {
    "keepDisplayOn": false,
    "allowDisplayOffWhileLocked": true,
    "mode": 0,
    "intervalHours": 0,
    "intervalMinutes": 1,
    "expirationDateTime": "2026-01-01T00:00:00Z",
    "customTrayTimes": {}
  }
}
```
- In `--use-pt-config` mode:
  - Create parent directory and default `settings.json` if missing.
  - Watch via `<common/SettingsAPI/FileWatcher.h>` with 500 ms atomic self-write suppression and debounced dispatch onto the main message-window thread.

### Runtime Architecture (`PowerToys.Awake.exe`)
1. **Single-instance mutex:** `Local\PowerToys_Awake_InstanceMutex` (exit 0 cleanly if already exists).
2. **Working directory:** Set to executable directory (so `Assets\Awake\*.ico` resolves cleanly).
3. **Power-state worker thread:**
   - Dedicated thread that owns ALL calls to `SetThreadExecutionState(...)` (Win32 tracks execution state per-thread!).
   - Receives updated `EXECUTION_STATE` values via mutex + condition_variable queue.
   - Always posts `ES_CONTINUOUS` before exiting.
4. **Hidden message window (`Awake.MessageWindow`):**
   - Owns the Win32 `NOTIFYICONDATAW` tray icon, context menu, and `WM_TIMER` for `TIMED` / `EXPIRABLE` expiration (or tick updates).
   - Calls `WTSRegisterSessionNotification(hwnd, NOTIFY_FOR_THIS_SESSION)` and handles `WM_WTSSESSION_CHANGE` (`WTS_SESSION_LOCK` -> `isScreenLocked = true`, `WTS_SESSION_UNLOCK` -> `isScreenLocked = false`), recomputing/reapplying state immediately.
   - Handles `WM_POWERBROADCAST` (`PBT_APMRESUMEAUTOMATIC`, `PBT_APMPOWERSTATUSCHANGE`) to reapply current active state.
   - Handles `RegisterWindowMessageW(L"TaskbarCreated")` to re-add tray icon after Explorer restarts.
5. **Process/Exit monitoring thread (or wait thread):**
   - Waits on `CommonSharedConstants::AWAKE_EXIT_EVENT` and, if `--pid > 0`, the opened `SYNCHRONIZE` handle to the parent process (if parent PID cannot be opened or has already exited, exit cleanly).
   - On signal, posts `WM_CLOSE` to the message window so shutdown resets execution state to `ES_CONTINUOUS`, removes tray icon, stops `FileWatcher`, joins worker threads, and exits `0`.
6. **CLI Precedence:**
   - If `--use-pt-config` is set, watch and apply `settings.json` (ignoring other mode flags).
   - Else if `--expire-at` is set, run `EXPIRABLE` until that timestamp.
   - Else if `--time-limit > 0`, run `TIMED` for that many seconds.
   - Else run `INDEFINITE` (with `--display-on`).
7. **Tray Icon & Menu:**
   - Mode icon: `disabled.ico` (`PASSIVE`), `indefinite.ico` (`INDEFINITE`), `timed.ico` (`TIMED`), `expirable.ico` (`EXPIRABLE`), fallback `Awake.ico`.
   - Tooltip shows `"PowerToys Awake"` plus current mode and remaining time / expiration.
   - Context menu items:
     - `Off (Passive)` (checked when `PASSIVE`)
     - `Keep awake indefinitely` (checked when `INDEFINITE`)
     - `Keep awake temporarily` popup submenu (from `GetEffectiveTrayTimes`, checked when `TIMED`)
     - `Keep awake until expiration` (disabled display item, checked when `EXPIRABLE`)
     - Separator
     - `Keep screen on` (checked when `keepDisplayOn`, disabled when `PASSIVE`)
     - `Allow display off when locked` (checked when `allowDisplayOffWhileLocked`, disabled when `PASSIVE || !keepDisplayOn`)
     - Separator
     - `Edit settings.json` (`ShellExecuteW` open on Awake's `settings.json`, creating it if missing)
     - `Exit`
   - When a mode/option changes via the tray menu in `--use-pt-config` mode (or when a timer expires in `--use-pt-config` mode), persist updated `settings.json` with self-write suppression.

## Verification (Worker)
Compile ONLY your 3 assigned `.vcxproj` files:
```powershell
. .\tools\build\build-common.ps1; Ensure-VsDevEnvironment | Out-Null
msbuild.exe src\modules\awake\AwakeModuleInterface\AwakeModuleInterface.vcxproj /p:Platform=x64 /p:Configuration=Debug /p:BuildProjectReferences=false /p:SkipLongPathsCheck=true '/p:SolutionDir=E:\Depot\TailoredPowerToys\' /m /nologo '/clp:Summary;ErrorsOnly;WarningsOnly'
msbuild.exe src\modules\awake\Awake\Awake.vcxproj /p:Platform=x64 /p:Configuration=Debug /p:BuildProjectReferences=false /p:SkipLongPathsCheck=true '/p:SolutionDir=E:\Depot\TailoredPowerToys\' /m /nologo '/clp:Summary;ErrorsOnly;WarningsOnly'
msbuild.exe src\modules\awake\Awake.UnitTests\Awake.UnitTests.vcxproj /p:Platform=x64 /p:Configuration=Debug /p:BuildProjectReferences=false /p:SkipLongPathsCheck=true '/p:SolutionDir=E:\Depot\TailoredPowerToys\' /m /nologo '/clp:Summary;ErrorsOnly;WarningsOnly'
```
Run `vstest.console.exe` on `x64\Debug\tests\Awake\Awake.UnitTests.dll` (must be 100% pass).
Report exact files created/modified, build results (0 errors/0 warnings), test counts, outputs verified (`PowerToys.AwakeModuleInterface.dll`, `PowerToys.Awake.exe`, 7 `.ico` files), and project GUIDs.
