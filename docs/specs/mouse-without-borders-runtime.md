# Spec: Mouse Without Borders — Module Interface & Native Runtime (`T5.2`)

Self-contained. Workers implement solely from this spec, `docs/specs/mouse-without-borders-protocol.md` (wire protocol, settings model) and `tailored` files. Do **not** inspect `main` or git history.

## Scope & Constraints
- **Allowed directories:**
  - `src/modules/MouseWithoutBorders/ModuleInterface/` (extracted from upstream in `T5.0`; harden in place)
  - `src/modules/MouseWithoutBorders/Runtime/` (new executable project)
  - `src/modules/MouseWithoutBorders/Assets/` (icons already present: `Logo.ico`, `Icon/Single.ico`, `Icon/Multiple.ico`, `Icon/SmallClipboard.ico`, `Icon/BigClipboard.ico`)
- **Consume, do not modify:** `src/modules/MouseWithoutBorders/MouseWithoutBordersLib/` (owned by `T5.1`; if the lib lacks something, report it — do not edit it). If `T5.2` starts before `T5.1` lands, code against the lib headers' agreed API and stub nothing inside the lib.
- **Do NOT modify:** `PowerToys.slnx`, `TASKBOARD.md`, `docs/`, `src/common/`, `src/runner/`, `src/settings-ui/`, other modules.
- Windows 11 only (`10.0.22000.0` min, SDK `10.0.26100.0`); configurations **`x64` and `ARM64` only** (remove any `Win32`); no x86/x64-only intrinsics/asm; C++23 (`stdcpplatest`), `/W4 /WX`, Code Analysis clean; **no ATL**, no C#/.NET/WinForms/WebView2; no `SpectreMitigation`.
- Allowed libs: Win32 system libs (`user32`, `gdi32`, `shell32`, `ole32`, `ws2_32`, `bcrypt`, `ncrypt`, `crypt32`, `windowscodecs` (WIC for PNG), `d3d11`, `dxgi`, `dwmapi`, `shcore`, `advapi32`, `wtsapi32`), `src/common/` libs (`logger`, `SettingsAPI`, `Themes`, `Version`), WIL, CppWinRT (already used by the module interface), Dear ImGui 1.92.7 from `vcpkg_installed` (as `src/modules/powerdisplay/PowerDisplay/` uses it). No new third-party deps.

## Projects & GUIDs
| Project | Path | GUID | Output |
|---|---|---|---|
| Module interface (existing) | `ModuleInterface/MouseWithoutBordersModuleInterface.vcxproj` | `{2833C9C6-AB32-4048-A5C7-A70898337B57}` (keep) | `PowerToys.MouseWithoutBordersModuleInterface.dll` |
| Runtime (new) | `Runtime/MouseWithoutBorders.vcxproj` | `{6B1E7C3A-2F44-4E6B-9A51-3C8D0E5F7A12}` | `PowerToys.MouseWithoutBorders.exe` (`Application`, `SubSystem=Windows`) |

Both output to `$(BinRoot)` (same folder as `PowerToys.exe`, so the module can launch the exe by bare name / module folder path). Runtime `ProjectReference`s `MouseWithoutBordersLib`, `logger`, `SettingsAPI` (mirror `PowerDisplay.vcxproj`). Use an app manifest (`Runtime/MouseWithoutBorders.manifest`): PerMonitorV2 DPI awareness, `asInvoker`, Win11 `supportedOS`, `uiAccess=false`. Icon resource from `..\Assets\Logo.ico`.

## Deferred in Phase 5 (document in code comments + README-level notes in this spec only)
- **Service mode** (`UseService`, SYSTEM service `PowerToys.MWB.Service`, `PowerToys.MouseWithoutBordersService.exe`, input on logon/secure desktop/screensaver desktop, SYSTEM-only DPAPI-NG key storage): **deferred**. Runtime runs only as an interactive user-session process. `UseService` is read but treated as `false`; a JSON value of `true` is ignored (logged once).
- Drag & drop between machines (`ClipboardDragDrop*`, `ExplorerDragDrop`), remote screen capture (`ClipboardCapture`, `CaptureScreenCommand`), the old WinForms UI (`ShowOriginalUI`), custom remote cursor drawing beyond a simple indicator (`DrawMouseEx`), and telemetry: **deferred**. Incoming packets of those types are parsed safely and ignored.
- Elevated-window input: a non-elevated process cannot inject into elevated windows (UIPI). Accepted limitation; do not request elevation.

## 1. Module interface hardening (`ModuleInterface/`)
Current state (as extracted): ATL-free, uses WIL/CppWinRT, `common/` SettingsAPI/logger, has service-management code, a firewall custom action, and `get_hotkeys` returning 4 hotkeys parsed from JSON.
Required changes:
1. **Remove service mode entirely**: delete `register_service`, service-path fix-up, `SERVICE_NAME` usage, `generateSecurityDescriptor.h` (and its include), `run_in_service_mode`, the `UseService` command-line argument and the service-mode switch in `update_state_from_settings`. Keep custom action `uninstall_service` **only** as best-effort cleanup of a stale stock service: open SCM with `SC_MANAGER_CONNECT`, `OpenServiceW(L"PowerToys.MWB.Service", SERVICE_STOP | DELETE)`; if it fails just log (no elevation request). Fix the existing handle leak (SCM handle never closed) and the `goto`.
2. **Process launch**: launch `<module folder>\PowerToys.MouseWithoutBorders.exe <runner_pid>` via `CreateProcessW` with an absolute application path (`get_module_folderpath(g_hInst_...)`), `bInheritHandles = FALSE`, `lpCurrentDirectory = module folder`; close `hThread` immediately; keep `hProcess`. Do not launch if already running (`is_process_running`).
3. **Shutdown** (`disable()`, `destroy()`, and Runner exit): signal a named event `Local\PowerToys_MWB_Exit_<runnerPid>` (create it in the module before launch, pass nothing else); wait up to 3000 ms on `hProcess`; only then `TerminateProcess`. Close handles exactly once (no double `CloseHandle`; reset `p_info`). Remove the unconditional `TerminateProcess` that currently precedes the graceful path. `shutdown_processes()` may still post `WM_CLOSE` to stray `PowerToys.MouseWithoutBorders.exe` windows (from older launches) then wait/terminate.
4. **Defaults**: `is_enabled_by_default()` returns `false` upstream while Runner registers `DefaultEnabled::Yes`; keep the Runner registration as-is and make the module return `false` (MWB opens network ports; must be opted in). Report this in your hand-off.
5. **Hotkeys**: keep `get_hotkeys` returning 4 entries in this order: `[0] ToggleEasyMouseShortcut`, `[1] LockMachineShortcut`, `[2] Switch2AllPCShortcut`, `[3] ReconnectShortcut`. Harden JSON parsing with per-field type checks (`json::has(obj, key, JsonValueType::Boolean/Number/Object)`), falling back to defaults (§4) on any missing/malformed field; never throw across the ABI. No `on_hotkey` behaviour: the runtime handles these keys in its own keyboard hook (same as upstream); return `false` from `on_hotkey` if present.
6. `set_config`: parse, save; never throw; signal the runtime to reload (it watches the file, see §3.7).
7. Keep `add_firewall` custom action (elevated `cmd.exe` with `netsh advfirewall firewall delete rule dir=in name=all program="<exe>"` then `add rule name="PowerToys.MouseWithoutBorders" dir=in action=allow program="<exe>" enable=yes remoteip=any profile=any protocol=tcp`).
8. Project: configurations come from the shared repo props (x64/ARM64 only) — verify no `Win32` `ProjectConfiguration`, no `SpectreMitigation`, `/W4 /WX`; keep CppWinRT/WIL package imports pointing at existing `packages\` versions (`Microsoft.Windows.CppWinRT.2.0.250303.1`, `Microsoft.Windows.ImplementationLibrary.1.0.260126.7`); the TraceLogging provider may stay (no telemetry upload).

## 2. Runtime process (`PowerToys.MouseWithoutBorders.exe`)
### 2.1 Startup
- Args: `[runner_pid]` (optional). If given, open the runner process with `SYNCHRONIZE` and exit when it exits; also wait on `Local\PowerToys_MWB_Exit_<runner_pid>`.
- Single instance: named mutex `Local\PowerToys.MouseWithoutBorders.SingleInstance`; second instance exits 0.
- `SetProcessDpiAwarenessContext(PER_MONITOR_AWARE_V2)` (manifest), logger init (`LogSettings::mouseWithoutBordersLoggerName` if available in `common/logger`; else `"mouse-without-borders"`).
- **Session check** (protocol spec §12): `ProcessIdToSessionId(GetCurrentProcessId())` vs `WTSGetActiveConsoleSessionId()`; desktop name via `GetUserObjectInformationW(GetThreadDesktop(...), UOI_NAME)`. Not allowed → tray tooltip `Not physical console session.` and keep retrying every 5 s (register `WTSRegisterSessionNotification` for `WTS_CONSOLE_CONNECT`/`WTS_SESSION_UNLOCK`).
- Load settings (lib `Settings`), resolve pairing key (Passthrough codec; empty → generate & save, `GeneratedKey = true`; `mwb-dpapi:` value → mode mismatch: tray balloon "Pairing key must be re-entered" and stay disconnected), ensure `MachineID` (generate & save if 0), seed `PackageID`, compute magic number once per key change (50001×SHA-512 — do it on a worker thread, not the UI thread).
- Machine name = `GetComputerNameExW(ComputerNamePhysicalNetBIOS)` (fallback `"RANDOM" + random int`).
- Ensure local name is in `MachineMatrixString` (fill first empty slot) — upstream behaviour.

### 2.2 Threads
- **UI thread**: hidden top-level window (class `PowerToys.MouseWithoutBorders`, not message-only, so the module's `WM_CLOSE` fallback can find it), tray icon, timers, hooks (LL hooks must live on a thread that pumps messages; put them on a dedicated **hook thread** with its own message loop to keep hook latency low).
- **Network**: one listener thread per port (15101 message, 15100 clipboard), one thread per message connection, short-lived threads/thread-pool work for clipboard transfers. All blocking sockets get timeouts per protocol spec §1. All threads observe a global stop token; shutdown closes sockets (`shutdown` + `closesocket`) to unblock reads, then joins.
- **Timer** (100 ms tick, mirrors upstream helper timer): every tick process reconnect requests; every 5 s `UpdateClientSockets` (connect to matrix machines that aren't connected; one outbound attempt per machine at a time; 60 s connect timeout); every 60 s send `Awake` (if `BlockScreenSaverOnOtherMachines` and real user input happened since last beat) else `Heartbeat`, and remove dead machines; every 300 s at least one `Heartbeat` regardless. On first successful socket open: `Hello` + `Heartbeat` to ALL. On graceful exit: `ByeBye` to ALL.

### 2.3 Input capture (controller side)
- `WH_MOUSE_LL` and `WH_KEYBOARD_LL` installed with `SetWindowsHookExW(..., GetModuleHandleW(nullptr), 0)`. Ignore events with `LLMHF_INJECTED`/`LLKHF_INJECTED` that we injected ourselves (tag injected input with `dwExtraInfo = 0x4D57420A` and skip those).
- State: `desMachineID` (where input goes; local ID = local control; `255` = ALL/"multiple mode").
- When `desMachineID != local`: swallow local events (return 1) and send `Mouse`/`Keyboard` packets (protocol spec §7.1/§7.2) to `desMachineID` (or ALL). Absolute coordinates relative to local primary screen. Keep the local cursor parked (center of primary, or hidden when `HideMouseAtScreenEdge`) and compute deltas from the parked point; `MoveMouseRelatively` → send relative encoding (±100000 offset).
- Edge switching (**Easy Mouse**, `EasyMouse`: 0 Disable, 1 Enable, 2 only while Ctrl held, 3 only while Shift held): when the cursor hits a desktop edge (SKIP_PIXELS=1) and the matrix has a neighbour (protocol spec §10), switch: send `HideMouse` to the previous remote (if any), set `desMachineID = neighbour`, send `MachineSwitched` to the new machine, compute the entry point on the opposite edge in universal coordinates. `WrapMouse` lets the last machine wrap to the first (maps to `MatrixCircle`). `DisableEasyMouseWhenForegroundWindowIsFullscreen` (foreground window covers its monitor and process name not in `EasyMouseFullscreenSwitchBlockExcludedApps`, case-insensitive) blocks edge switching. `BlockMouseAtScreenCorners` blocks within 100 px of corners.
- Controlled machine reaching its edge: it sends `NextMachine` (`Des` = controller, `Md.X/Y` = universal entry point, `Md.WheelDelta` = next machine ID) — handled by the controller which switches.
- **Release keys** on every switch away (send key-ups for any modifier currently held to the old target; locally `SendInput` key-ups for held modifiers when control returns).

### 2.4 Hotkeys (checked in the keyboard hook before forwarding)
- Read from settings (protocol spec §13). Defaults: `ToggleEasyMouseShortcut` Win+Ctrl+Alt+E, `LockMachineShortcut` Win+Ctrl+Alt+L, `ReconnectShortcut` Win+Ctrl+Alt+R, `Switch2AllPCShortcut` unassigned; `HotKeySwitchMachine` = F1 (0x70).
- Match = key-down of `code` with exactly the configured Win/Ctrl/Alt/Shift state.
  - **Switch2AllPC**: toggle multiple mode (`desMachineID = 255` ↔ back to local).
  - **ToggleEasyMouse**: only when `EasyMouse ∈ {0,1}`: flip 0↔1, save settings, tray balloon `Easy Mouse has been toggled to [Enable|Disable] by a hotkey.`; swallow.
  - **LockMachine**: second press within 500 ms → lock all: temporarily switch to multiple mode, send the hotkey's key-downs then key-ups to ALL (so remote MWBs lock), restore mode, `LockWorkStation()`. Otherwise just forward. Swallow.
  - **Reconnect**: tray balloon `Reconnecting...`, close and reopen all sockets; swallow.
  - **Ctrl+Alt+(F1..F4)** (i.e. `HotKeySwitchMachine + 0..3`, without Shift/Win): switch to matrix slot `i` if non-empty; swallow. Ctrl+Alt with Shift or Win otherwise passes through.

### 2.5 Input injection (controlled side)
- `SendInput` only; keyboard per protocol spec §7.1, mouse per §7.2 (absolute → `MOUSEEVENTF_ABSOLUTE|MOUSEEVENTF_MOVE` on primary-screen 0..65535 scale; buttons/wheel from `dwFlags` message id; X buttons use `WheelDelta` high word as `XBUTTON1/2`). Tag `dwExtraInfo = 0x4D57420A`.
- After an injected move, run edge detection (protocol spec §10) as the controlled machine → `NextMachine` (rate limit 100 ms).
- `DrawMouseCursor`: when this machine is controlled and the cursor is hidden by a remote parking, ensure it's visible (simple approach: no custom cursor window required in Phase 5).
- Receiving `HideMouse` (and whenever this machine loses control): park the cursor at x = horizontal center of the primary screen, y = `primary.top + 4` if `HideMouseAtScreenEdge` else the vertical center; release all held keys.

### 2.6 Clipboard
- `ShareClipboard` gates everything; `TransferFile` gates file transfer.
- Monitor with `AddClipboardFormatListener` on the hidden window. Ignore changes within 1000 ms of our own clipboard writes and repeats of identical data (unless a machine switch happened since).
- Text: gather `CF_UNICODETEXT`, `RegisterClipboardFormatW(L"Rich Text Format")`, `RegisterClipboardFormatW(L"HTML Format")` → encode per protocol spec §9 → if ≤ 1 MiB send small clipboard (§8.1) to ALL except self; else `Clipboard` beat.
- Image: `CF_DIB`/`CF_DIBV5` → PNG via WIC → same size rules.
- File: `CF_HDROP` with exactly one non-directory file ≤ 100 MiB → keep path, send `Clipboard` beat; directory or too big → keep the error notice string (protocol spec §8.2) and send the beat.
- Receive small: set clipboard (text formats as decoded; image PNG → decode via WIC → `CF_DIB`; also set `PNG` registered format).
- Pull big data on `MachineSwitched` (within 30 s of the beat) per protocol spec §8.3; files saved to `<Desktop>\MouseWithoutBorders\…` and put on the clipboard as `CF_HDROP`.
- `ShowClipboardAndNetworkStatusMessages` controls tray balloons for clipboard/network status.

### 2.7 Settings reload
- Watch `%LOCALAPPDATA%\Microsoft\PowerToys\MouseWithoutBorders\` with `ReadDirectoryChangesW` (or `FindFirstChangeNotificationW` + debounce 250 ms) for `settings.json` changes (Settings GUI / module `set_config` writes it).
- On change: reload; if `SecurityKey` or `TCPPort` changed → recompute magic, reopen all sockets; if `MachineMatrixString`/`MatrixOneRow` changed → broadcast matrix (protocol spec §10); hotkeys/options apply live.
- Runtime writes settings only for: generated key, `MachineID`, `PackageID` (periodic, e.g. every 60 s and at exit), `MachinePool`, matrix received from peers, EasyMouse toggle. Writes are atomic and must not clobber unrelated keys (read-modify-write via the lib).

### 2.8 Tray & pairing/status UI (no WinForms)
- Tray icon (`Shell_NotifyIconW`, `NOTIFYICON_VERSION_4`): `Assets\Logo.ico`; tooltip shows `Mouse Without Borders — <n> connected`; balloons via `NIF_INFO`.
- Tray menu: `Connected machines ▸` (read-only list with status), `Pair / Setup…`, `Reconnect`, `Switch to all PCs` (check), `Easy Mouse` (check), `Open settings file`. Show `Exit` only when launched without `runner_pid` (under Runner, the module enable/disable controls lifetime).
- **Pair / Setup… dialog** (Dear ImGui, Win32 + D3D11 backend). It follows [visual-identity.md](visual-identity.md) and compiles the shared theme, fonts and widgets of the settings app:
  - Shows **this machine's** name and pairing key (masked by default, `Show` toggle, `Copy`), `Generate new key` (confirm; saves and reconnects).
  - `Connect to another PC`: fields *remote PC name* + *security key* (whitespace stripped, validated per protocol spec §2.1) → save key, add the remote name to the first empty matrix slot, save, reconnect.
  - Matrix editor: 4 slots (combo of known pool names + free text), `One row` / `Two rows` toggle, `Wrap (circle)` toggle, per-slot status in words plus a dot (connected) or ring (not connected). Every change saves `MachineMatrixString`/`MatrixOneRow` and broadcasts matrix.
  - Firewall hint text: "If other PCs can't connect, allow TCP 15100–15101 in Windows Firewall" + button that runs the same elevated `netsh` command as the module's `add_firewall` action.
  - Dialog runs on its own thread / window and closes cleanly on runtime shutdown.
- Settings GUI v2 integration (catalog/schema) is **not** in this task (Orchestrator/Settings task); the runtime must just honour the JSON contract.

### 2.9 Shutdown
On exit event / runner exit / `WM_CLOSE` / tray Exit: send `ByeBye` (best effort, 500 ms), unhook hooks (`UnhookWindowsHookEx`), remove clipboard listener and tray icon, stop listeners, close sockets, join threads (bounded 2 s each), save `PackageID`/`LastX`/`LastY`, release mutex, exit 0. Must never leave hooks installed or input swallowed if a thread crashes: install an unhandled-exception filter that unhooks and restores local control.

## 3. Settings GUI v2 contract (for the Orchestrator / Settings task)
- `enabled` key: `MouseWithoutBorders`; DLL `PowerToys.MouseWithoutBordersModuleInterface.dll`; already registered in `src/runner/main.cpp` and `SettingsModel.cpp` slot 7.
- Ledger rows: `ToggleEasyMouseShortcut` (Win+Ctrl+Alt+E), `LockMachineShortcut` (Win+Ctrl+Alt+L), `ReconnectShortcut` (Win+Ctrl+Alt+R), `Switch2AllPCShortcut` (unassigned). Fixed: Ctrl+Alt+F1..F4 (`HotKeySwitchMachine`).
- Schema candidates (Bool unless stated): `WrapMouse`, `ShareClipboard`, `TransferFile`, `HideMouseAtScreenEdge`, `DrawMouseCursor`, `ValidateRemoteMachineIP`, `SameSubnetOnly`, `BlockScreenSaverOnOtherMachines`, `MoveMouseRelatively`, `BlockMouseAtScreenCorners`, `ShowClipboardAndNetworkStatusMessages`, `DisableEasyMouseWhenForegroundWindowIsFullscreen`, `EasyMouse` (Enum: Disable/Enable/Ctrl/Shift), `TCPPort` (Int, read-only/advanced), `Name2IP` (String, multiline), `EasyMouseFullscreenSwitchBlockExcludedApps` (StringList). `SecurityKey`, `MachineMatrixString`, `MachinePool`, `MachineID`, `LastX/Y`, `PackageID`, `UseService`, `ShowOriginalUI`, `FirstRun`, `FirstCtrlShiftS`, `DeviceID`, `AllowNonConsoleSessions` are **not** shown (pairing happens in the runtime dialog).

## 4. Hotkey defaults (exact JSON)
```json
"ToggleEasyMouseShortcut": {"win":true,"ctrl":true,"alt":true,"shift":false,"code":69,"key":"E"},
"LockMachineShortcut":     {"win":true,"ctrl":true,"alt":true,"shift":false,"code":76,"key":"L"},
"ReconnectShortcut":       {"win":true,"ctrl":true,"alt":true,"shift":false,"code":82,"key":"R"},
"Switch2AllPCShortcut":    {"win":false,"ctrl":false,"alt":false,"shift":false,"code":0,"key":""}
```

## 5. Interop smoke test (manual, Orchestrator)
With a stock PowerToys (current release with the "MWB\x01" protocol) on a second PC: same key on both, add each other's name, verify connection, cursor crossing both ways, keyboard, small text clipboard both ways, >1 MiB text and a file via clipboard, Reconnect hotkey, ByeBye on disable.

## Verification (Worker)
```powershell
msbuild src\modules\MouseWithoutBorders\ModuleInterface\MouseWithoutBordersModuleInterface.vcxproj /p:Configuration=Debug /p:Platform=x64 /p:BuildProjectReferences=false /p:SkipLongPathsCheck=true '/p:SolutionDir=E:\Depot\TailoredPowerToys\' /m:1 /nr:false
msbuild src\modules\MouseWithoutBorders\Runtime\MouseWithoutBorders.vcxproj /p:Configuration=Debug /p:Platform=x64 /p:BuildProjectReferences=false /p:SkipLongPathsCheck=true '/p:SolutionDir=E:\Depot\TailoredPowerToys\' /m:1 /nr:false
```
(Runtime requires `MouseWithoutBordersLib.lib`, `logger.lib`, `SettingsAPI.lib` already built in `artifacts\bin\x64\Debug\`.) Exit code 0, zero warnings. Do not run full-solution builds or `vstest.console.exe`. Report files changed and deviations.
