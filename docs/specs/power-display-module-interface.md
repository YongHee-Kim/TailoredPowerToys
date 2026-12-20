# Spec: Native C++ Power Display Module Interface (`T4.2a`)

## Scope & Constraints
- **Allowed directory:** `src/modules/powerdisplay/PowerDisplayModuleInterface/` only.
- **Do NOT modify:** `PowerToys.slnx`, `TASKBOARD.md`, `docs/`, `src/common/`, `src/runner/`, `PowerDisplayLib/`, `PowerDisplay/`, or other modules.
- **Target OS & Arch:** Windows 11 only (`10.0.22000.0` min, `10.0.26100.0` SDK), `x64` and `ARM64` only. No `Win32` configs, no Win10 shims, no x86/x64-only intrinsics/asm, zero ATL dependency (`<atlstr.h>`/`CAtlFile`/`CString` must be removed!).
- **Pure native C++23 (`stdcpplatest`, `/W4 /WX`).** Zero C#, zero .NET.

## Project
- `src/modules/powerdisplay/PowerDisplayModuleInterface/PowerDisplayModuleInterface.vcxproj`
- Existing GUID: `{d1234567-8901-2345-6789-abcdef012345}`
- Output: `$(RepoRoot)$(Platform)\$(Configuration)\PowerToys.PowerDisplayModuleInterface.dll`

## Requirements

### 1. Replace ATL & Fix Pipe Startup Race (`PowerDisplayProcessManager.h`/`.cpp`)
- Remove `<atlstr.h>`, `CAtlFile`, and `CString`; use `wil::unique_hfile`, `WriteFile`, and `std::wstring`.
- In `start_named_pipe_server` / `refresh`:
  1. Generate unique pipe name `powertoys_power_display_<uuid>` (`UuidCreate` + `UuidToStringW` + `RpcStringFreeW`).
  2. Create named pipe `\\.\pipe\<pipe_name>` via `CreateNamedPipeW` (`PIPE_ACCESS_OUTBOUND | FILE_FLAG_OVERLAPPED`, `PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT`, max instances `1`, buffer `16384`) **BEFORE** launching `PowerToys.PowerDisplay.exe` so there is zero startup race!
  3. Launch `<moduleFolder>\PowerToys.PowerDisplay.exe <runner_pid> <pipe_name>` directly (NO `WinUI3Apps\` prefix!) via `CreateProcessW` with `bInheritHandles = FALSE` and `lpCurrentDirectory = moduleFolder`.
  4. Wait for client connection using overlapped `ConnectNamedPipe` (timeout 10000 ms; handle `ERROR_PIPE_CONNECTED` and `ERROR_IO_PENDING` cleanly).
  5. Keep exact UTF-16LE message framing:
     - `L"Toggle\r\n"`
     - `L"ApplyProfile <name>\r\n"`
     - `L"TerminateApp\r\n"`
     Write `static_cast<DWORD>(message.size() * sizeof(wchar_t))` bytes via `WriteFile` (with overlapped event + bounded timeout or clean error handling so a stalled client can't hang Runner).
- Clean handle management:
  - Close `pi.hThread` immediately after `CreateProcessW`.
  - Close `m_write_pipe` and `m_hProcess` cleanly on stop/error/destructor; call `TerminateProcess` only if process does not exit within 3000 ms after `TerminateApp\r\n`.

### 2. Harden `dllmain.cpp`
- Default activation shortcut: `Win+Ctrl+Shift+P` (`code 0x50`).
- Harden hotkey JSON parsing with per-field `json::has` type checks so missing/partial/malformed `settings.json` falls back cleanly to defaults without throwing.
- Ensure `disable()` and `destroy()` cleanly signal `m_hStopEvent`, join `m_toggleEventThread` and `m_autoDisableEventThread`, stop `m_processManager`, and close all event handles without double-closing.
- Ensure `PowerDisplayModuleInterface.vcxproj` has NO `Win32` configs, NO `SpectreMitigation`, clean under `/W4 /WX` + Code Analysis.

## Verification (Worker)
Compile ONLY your assigned `.vcxproj`:
```powershell
. .\tools\build\build-common.ps1; Ensure-VsDevEnvironment | Out-Null
msbuild.exe src\modules\powerdisplay\PowerDisplayModuleInterface\PowerDisplayModuleInterface.vcxproj /p:Platform=x64 /p:Configuration=Debug /p:BuildProjectReferences=false /p:SkipLongPathsCheck=true '/p:SolutionDir=E:\Depot\TailoredPowerToys\' /m:1 /nr:false /nologo '/clp:Summary;ErrorsOnly;WarningsOnly'
```
Report exact modified files, build results (0 errors/0 warnings), verified output path/size (`PowerToys.PowerDisplayModuleInterface.dll`), and confirm zero ATL headers remain.
