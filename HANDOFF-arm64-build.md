# Handoff: ARM64 build of Tailored PowerToys (2026-12-21)

## Goal
Build this repo (branch `tailored`) for the user's Windows ARM64 machine (Surface, Snapdragon SQ2, Windows 11 26100).

## Status
- **Build: succeeds** (ARM64 / Release). Output is in `ARM64\Release\` (PowerToys.exe, PowerToys.Settings.exe, module DLLs/EXEs).
- **Run: `PowerToys.exe` crashes on startup** (APPCRASH, exception 0x80000003, faulting module KERNELBASE.dll). Not yet fixed.

## What was done
1. Read `AGENTS.md`, `tools/build/BUILD-GUIDELINES.md`. Build command used:
   `.\tools\build\build.ps1 -Platform arm64 -Configuration Release` (from repo root; builds `PowerToys.slnx`, ~18 min).
2. First build failed with two problems:
   - **Missing ATL** (`atlstr.h`, `atlbase.h` not found). Fixed by adding VS Build Tools 2022 components `Microsoft.VisualStudio.Component.VC.ATL` and `...VC.ATL.ARM64` via `setup.exe modify` (elevated; first attempt failed with 8006 because idle MSBuild node processes from my build were locking files; I stopped those by PID and retried successfully). This is a machine-level change.
   - **MouseWithoutBorders `constexpr` error C3615**: `Rect::Width()/Height()` were not `constexpr` but were called from `constexpr` functions. Fixed in `src/modules/MouseWithoutBorders/Runtime/RuntimeLogic.h` (lines ~28-29). **Uncommitted.**
3. Second build completed with exit code 0.
4. The PC bugcheck'd (0x0000000A, IRQL_NOT_LESS_OR_EQUAL) around the time of the build session. Cause **unknown**; a kernel-mode driver fault is the usual reason and a compiler/ATL install is not a known cause. Event timestamps are inconsistent so it can't be tied to a step. A minidump is in `C:\WINDOWS\Minidump`; not analyzed. The build had already finished (log ends `[BUILD] Local projects built; exiting.`).
5. User reported PowerToys.exe won't launch. Reproduced: it exits ~6 s after start (WER entries in the Application log).

## Crash diagnosis so far
Wrote a small debugger harness (`C:\Users\Maste\AppData\Local\Temp\claude\s\189040432097\scratchpad\dbgrun.py`; run with `python -I dbgrun.py <exe> <seconds>`). It runs the exe under the debug API and prints OutputDebugString text plus a symbolized stack at the first break. Result (reproducible):

```
KERNELBASE!DebugBreak
PowerToys.exe  Microsoft::Windows::ApplicationModel::WindowsAppRuntime::Common::`dynamic initializer for 'g_autoInitialize''+0x54
ucrtbase!initterm
PowerToys.exe  __scrt_common_main_seh -> WinMainCRTStartup
```

So the runner dies **during CRT static initialization**, before `WinMain`, in the Windows App SDK auto-initializer (`g_autoInitialize`), which calls `DebugBreak` (this is the WindowsAppSDK header-only auto-init path; it normally breaks when bootstrapping the Windows App Runtime fails). That is why no runner log is written.

## Hypotheses / next steps (not yet verified)
1. The Windows App Runtime framework package matching the SDK version used by the build is not installed on this ARM64 machine (check `Get-AppxPackage *WindowsAppRuntime*` for ARM64 entries and compare with the version in the NuGet package the build restored; `Microsoft.WindowsAppRuntime.Bootstrap.dll` is in `ARM64\Release`).
2. The runner shouldn't be using the WinAppSDK auto-initializer at all in this "pure native C++" fork. Find which project/props pulls in `Microsoft.WindowsAppSDK` for `runner.vcxproj` (check `src/runner/runner.vcxproj`, `Directory.Packages.props`, `Cpp.Build.props`) and either define `WindowsAppSDKSelfContained`/disable auto-init (`/p:WindowsAppSdkBootstrapInitialize=false` / `<WindowsAppSdkBootstrapInitialize>false</WindowsAppSdkBootstrapInitialize>`) or remove the dependency. Check whether a unpackaged-app bootstrap was intended (`TASKBOARD.md` says zero .NET / minimal native).
3. Use `dbgrun.py` again after any change; it also prints `[ODS]` debug strings, which may contain the bootstrap HRESULT.
4. Optionally analyze the kernel minidump (WinDbg / WhoCrashed) if crashes recur; unrelated to the above as far as is known.

## Housekeeping
- Uncommitted: `RuntimeLogic.h` change, and this file (untracked). Nothing committed or pushed.
- Build logs: `artifacts\logs\PowerToys\build.release.arm64.{all,errors,warnings}.log` and `.trace.binlog`.
- Note from TASKBOARD: on this repo, full-solution builds are meant to be run by the Orchestrator; `x64` was the previously verified target, ARM64 had not been verified locally before this session.
- No PowerToys/WerFault processes from my testing are left running (last check). The debug harness terminates the process it starts.
