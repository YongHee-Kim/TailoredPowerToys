# Tailored PowerToys — Orchestrator Taskboard

Minimal, pure native C++ PowerToys (zero C# / zero .NET SDK) tailored to 8 modules, using direct JSON configuration until a replacement Settings UI is built.

## Operating Rules

- **Target platform policy:**
  - **OS:** Windows 11 only (`WindowsTargetPlatformMinVersion = 10.0.22000.0`, `WindowsTargetPlatformVersion = 10.0.26100.0`). No Windows 10 compatibility shims or fallbacks in ported/new code.
  - **Architectures:** `x64` and `ARM64` only (enforced by `PTPLATFORM` in `Directory.Build.targets` and `tools/build/build.ps1`). All new/ported C++ code must remain ARM64-clean (no x86/x64-only intrinsics/asm or 32-bit pointer assumptions).
  - **Local host note:** This x64 host currently has MSVC `x64` tools installed (not `VC.Tools.ARM64` yet); `x64` is verified locally today and `ARM64` cross-compilation becomes available once the VS C++ ARM64 build tools component is installed.
- **Branch isolation:**
  - `main` retains the full upstream reference repo (and handoff commit `a701ffeb4`). **Only the Orchestrator** reads `main` or upstream git history.
  - `tailored` holds **only** the minimal native C++ code needed for this project, plus `TASKBOARD.md` and `docs/specs/`.
  - **Subagents** work strictly inside `tailored`, must never inspect `main` or git history, and work solely from `tailored` files + Orchestrator-authored specs.
- **Concurrency cap:** Maximum **2** subagents running concurrently.
- **Build & test discipline:**
  - Concurrent workers compile only their assigned `.vcxproj` with `/p:BuildProjectReferences=false /p:SkipLongPathsCheck=true`.
  - Only the Orchestrator edits `PowerToys.slnx`, `TASKBOARD.md`, runs full-solution Debug/Release builds, runs `vstest.console.exe`, and commits atomically on `tailored`.
- **Kept modules (8):**
  1. Always On Top (`alwaysontop`) — native C++
  2. Grab And Move (`GrabAndMove`) — native C++
  3. Shortcut Guide (`ShortcutGuide`) — native C++/Direct2D V1 restored from `9699d8a80~1`
  4. Awake — native C++ port (Phase 2)
  5. Color Picker — native C++ port (Phase 2)
  6. File Explorer Add-ons — native C++ COM handlers scoped to SVG (preview + thumbnail), Markdown (preview), PDF (preview + thumbnail) (Phase 3)
  7. Power Display — native C++ port (Phase 4)
  8. Mouse Without Borders — native C++ port, wire-compatible with stock PowerToys MWB on other PCs (Phase 5)

---

## Phased Backlog

| ID | Phase | Title | Status | Owner | Scope / Dir | Spec | Deps | Verification / Review Notes |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| T0.1 | Phase 0 | Commit handoff snapshot on `main` | DONE | Orchestrator | `main` branch | — | — | Committed `a701ffeb4` cleanly on `main`. |
| T0.2 | Phase 0 | Create `tailored` branch & pure-C++ baseline build | DONE | Orchestrator | repo root, `PowerToys.slnx`, MSBuild props | — | T0.1 | Stripped non-native/unused files (0 `.cs`/`.csproj` in `src/` and `tools/`), restored `ShortcutGuide` V1, trimmed root props & `PowerToys.slnx` to 19 C++ projects. Clean `x64 Debug` build passed (exit 0, 1m28s). |
| T0.3 | Phase 0 | Create taskboard & Phase 1 specs | DONE | Orchestrator | `TASKBOARD.md`, `docs/specs/` | — | T0.2 | Taskboard + `runner-minimalization.md` + `shortcut-guide.md` created. |
| T1.1 | Phase 1 | Runner minimalization & JSON-only settings UX | DONE | Worker A (`cpp-worker`) | `src/runner/` | [runner-minimalization.md](docs/specs/runner-minimalization.md) | T0.2, T0.3 | Approved. 11 files in `src/runner/`; trimmed `knownModules[]` to 8 (`DefaultEnabled::Yes`), missing DLLs skipped gracefully, dead launches removed, JSON-only tray menu + debounced `FileWatcher` hot-reload. |
| T1.2 | Phase 1 | Restore & adapt native C++ Shortcut Guide V1 | DONE | Worker B (`cpp-worker`) | `src/modules/ShortcutGuide/` | [shortcut-guide.md](docs/specs/shortcut-guide.md) | T0.2, T0.3 | Approved. 6 files in `src/modules/ShortcutGuide/`; removed `SpectreMitigation` & stale toolsets, fixed `on_hotkey(WIN_KEY_HOLD_HOTKEY_ID)`, cleanup handles/hooks, hardened JSON parsing. |
| T1.3 | Phase 1 | Phase 1 integration review, wire `ShortcutGuide` into `PowerToys.slnx`, Debug+Release build & Runner tests | DONE | Orchestrator | `PowerToys.slnx`, `x64/` | — | T1.1, T1.2 | Wired `/modules/ShortcutGuide/` into `PowerToys.slnx` (21 projects). Full `x64 Debug` (21s, exit 0) and `x64 Release` (2m33s, exit 0) passed; 61/63 Runner unit tests passed (2 pre-existing `SettingsCliTests` ACL failures); 0 forbidden binaries, 13 SVGs in both configs. |
| T2.0 | Phase 2 | Draft Awake & Color Picker specs from `main` | DONE | Orchestrator | `docs/specs/`, `src/modules/awake/`, `src/modules/colorPicker/` | [awake.md](docs/specs/awake.md), [color-picker.md](docs/specs/color-picker.md) | T1.3 | Extracted native C++ interfaces & icon/cursor assets from `main` (0 `.cs`/`.csproj`/`.xaml`), authored self-contained specs. |
| T2.1 | Phase 2 | Native C++ Awake port | DONE | Worker A (`cpp-worker`) | `src/modules/awake/` | [awake.md](docs/specs/awake.md) | T2.0 | Approved. Pure C++23 `PowerToys.Awake.exe` + hardened `AwakeModuleInterface.dll` + 17/17 unit tests passing, 7 `.ico` assets. |
| T2.2 | Phase 2 | Native C++ Color Picker port | DONE | Worker B (`cpp-worker`) | `src/modules/colorPicker/` | [color-picker.md](docs/specs/color-picker.md) | T2.0 | Approved. Pure C++23 `PowerToys.ColorPickerUI.exe` (16 formats, D2D zoom overlay + Win11 editor) + hardened `ColorPicker.dll` + 13/13 unit tests passing. |
| T2.3 | Phase 2 | Phase 2 integration review | DONE | Orchestrator | `PowerToys.slnx`, `x64/` | — | T2.1, T2.2 | Wired 6 projects into `PowerToys.slnx` (27 total). `x64 Debug` (21s, exit 0) & `x64 Release` (56s, exit 0) passed; `Awake` 17/17, `ColorPicker` 13/13, `Runner` 61/63 (2 pre-existing ACL tests); 0 forbidden binaries, 0 `.cs`/`.csproj`/`.xaml` in `src/` & `tools/`. |
| TS.0 | Phase S (Priority) | Add Dear ImGui via vcpkg, `NOTICE.md`, author Settings GUI specs | DONE | Orchestrator | `vcpkg.json`, `NOTICE.md`, `docs/specs/` | [settings-gui.md](docs/specs/settings-gui.md), [runner-settings-integration.md](docs/specs/runner-settings-integration.md) | T2.3 | Installed `imgui[win32-binding,dx11-binding]@1.92.7` (`x64-windows-static`, 8.1s, exit 0). |
| TS.1 | Phase S (Priority) | Native C++ Dear ImGui Settings GUI (`PowerToys.Settings.exe`) | DONE | Worker A (`cpp-worker`) | `src/settings-ui/` | [settings-gui.md](docs/specs/settings-gui.md) | TS.0 | Approved. Win32 + DX11 + Dear ImGui `1.92.7` (`883 KB` Release), menu bar (`Main`/`About`), empty left panel, 5×5 identical-size module toggle grid, 9/9 unit tests passing. |
| TS.2 | Phase S (Priority) | Runner ↔ ImGui Settings GUI integration | DONE | Worker B (`cpp-worker`) | `src/runner/` | [runner-settings-integration.md](docs/specs/runner-settings-integration.md) | TS.0 | Approved. `Settings` launches/focuses `PowerToys.Settings.exe`, preserves `Edit settings.json` (`40009`), `Reload settings` (`40008`), `Close` (`40001`). |
| TS.3 | Phase S (Priority) | Phase S integration review, wire `SettingsUI` into `PowerToys.slnx`, builds & tests | DONE | Orchestrator | `PowerToys.slnx`, `x64/` | — | TS.1, TS.2 | Wired 2 projects into `PowerToys.slnx` (29 total). `x64 Debug` (23s, exit 0) & `x64 Release` (50s, exit 0) passed; `SettingsUI` 9/9, `Awake` 17/17, `ColorPicker` 13/13, `Runner` 61/63; 0 `.cs`/`.csproj`/`.xaml`, no `imgui.ini`. |
| T3.0 | Phase 3 | Draft scoped File Explorer Add-ons spec from `main` | DONE | Orchestrator | `docs/specs/`, `src/modules/previewpane/` | [file-explorer-core-pdf.md](docs/specs/file-explorer-core-pdf.md), [file-explorer-svg-markdown.md](docs/specs/file-explorer-svg-markdown.md) | TS.3 | Extracted native C++ `powerpreview` & `FileExplorerDllExporter` from `main` (0 `.cs`/`.csproj`/`.xaml`). Scoped strictly to 5 handlers (SVG prev/thumb, MD prev, PDF prev/thumb). |
| T3.1 | Phase 3 | Native COM host + `powerpreview` + PDF handlers (`Windows.Data.Pdf`) | DONE | Worker A (`cpp-worker`) | `src/modules/previewpane/{powerpreview,FileExplorerDllExporter,PdfHandlers,PdfHandlers.UnitTests}/` | [file-explorer-core-pdf.md](docs/specs/file-explorer-core-pdf.md) | T3.0 | Approved. Trimmed to 5 scoped CLSIDs, fixed 64-bit `HWND` hex/handles/`LR_CREATEDIBSECTION`, removed `.WebView2`, added WIC DPI scaler for `Windows.Data.Pdf`, 6/6 unit tests passing. |
| T3.2 | Phase 3 | Native SVG (`ID2D1DeviceContext5`) + Markdown (D2D/DWrite) handlers | DONE | Worker B (`cpp-worker`) | `src/modules/previewpane/{SvgHandlers,MarkdownPreviewHandler,SvgMarkdown.UnitTests}/` | [file-explorer-svg-markdown.md](docs/specs/file-explorer-svg-markdown.md) | T3.0 | Approved. Direct2D 1.3 SVG (transparent alpha preserved) + pure C++23 CommonMark/GFM parser & D2D/DWrite viewer, 15/15 unit tests passing. |
| T3.3 | Phase 3 | Phase 3 integration review | DONE | Orchestrator | `PowerToys.slnx`, `x64/` | — | T3.1, T3.2 | Wired 9 projects into `PowerToys.slnx` (38 total). `x64 Debug` (22s, exit 0) & `x64 Release` (1m10s, exit 0) passed; `Pdf` 6/6, `SvgMd` 15/15, `SettingsUI` 9/9, `Awake` 17/17, `ColorPicker` 13/13, `Runner` 61/63; 0 WebView2 refs, 0 `.cs`/`.csproj`/`.xaml`. |
| T4.0 | Phase 4 | Draft Power Display spec from `main` | DONE | Orchestrator | `docs/specs/`, `src/modules/powerdisplay/` | [power-display-engine.md](docs/specs/power-display-engine.md), [power-display-module-interface.md](docs/specs/power-display-module-interface.md), [power-display-ui.md](docs/specs/power-display-ui.md) | T3.3 | Extracted `PowerDisplayModuleInterface` & `PowerDisplay.ico` from `main` (0 `.cs`/`.csproj`/`.xaml`). Authored 3 specs. |
| T4.1 | Phase 4 | Native DDC/CI + WMI monitor engine & profiles (`PowerDisplayLib`) | DONE | Worker A (`cpp-worker`) | `src/modules/powerdisplay/{PowerDisplayLib,PowerDisplay.UnitTests}/` | [power-display-engine.md](docs/specs/power-display-engine.md) | T4.0 | Approved. Pure C++23 `PowerDisplayLib.lib` (DDC/CI, WMI, MCCS parser, linked brightness, strict RFC-8259 JSON settings/profiles), 14/14 unit tests passing. |
| T4.2a | Phase 4 | Module interface (`PowerDisplayModuleInterface`, ATL-free) | DONE | Worker B (`cpp-worker`) | `src/modules/powerdisplay/PowerDisplayModuleInterface/` | [power-display-module-interface.md](docs/specs/power-display-module-interface.md) | T4.0 | Approved. Zero ATL, pipe-before-launch, overlapped I/O, direct exe launch, hardened lifecycle/hotkey parsing. |
| T4.2b | Phase 4 | Native Dear ImGui flyout UI + tray + Identify overlays | DONE | Worker C (`cpp-worker`) | `src/modules/powerdisplay/PowerDisplay/` | [power-display-ui.md](docs/specs/power-display-ui.md) | T4.1, T4.2a | Approved. Win32 + DX11 + Dear ImGui `1.92.7` (`1.54 MB` Release), async coalesced hardware worker, tray icon, 2.5s click-through Identify overlays. |
| T4.3 | Phase 4 | Phase 4 integration review | DONE | Orchestrator | `PowerToys.slnx`, `x64/` | — | T4.1, T4.2a, T4.2b | Wired 4 projects into `PowerToys.slnx` (42 total). `x64 Debug` (22s, exit 0) & `x64 Release` (1m1s, exit 0) passed; all 7 test suites ran (`PowerDisplay` 14/14, `Pdf` 6/6, `SvgMd` 15/15, `SettingsUI` 9/9, `Awake` 17/17, `ColorPicker` 13/13, `Runner` 61/63); 0 ATL/Win32/C#. |
| T5.0 | Phase 5 | Draft wire-compatible Mouse Without Borders spec from `main` | TODO | Orchestrator | `docs/specs/` | — | T4.3 | Exact ports, cipher/key derivation, framing, handshake, packet structs. |
| T5.1 | Phase 5 | Stock-compatible wire protocol, crypto/handshake, sockets & packet tests | TODO | Worker | `src/modules/MouseWithoutBorders/` | TBD | T5.0 | Byte-accurate interop tests vs stock protocol spec. |
| T5.2 | Phase 5 | Module interface, input hooks/injection, clipboard/file transfer, JSON config | TODO | Worker | `src/modules/MouseWithoutBorders/` | TBD | T5.0, T5.1 | Full runtime integration with Runner. |
| T5.3 | Phase 5 | Phase 5 integration review | TODO | Orchestrator | `PowerToys.slnx` | — | T5.1, T5.2 | Diff review, Debug+Release build, unit tests. |
| T6.1 | Phase 6 | End-to-end Release build, all unit tests & live 8-module smoke test | TODO | Orchestrator | repo-wide | — | T5.3 | Verify all 8 modules load, zero popups, JSON hot-reload works. |

---

## Review Log

| Date | Task | Reviewer | Outcome | Notes |
| --- | --- | --- | --- | --- |
| 2026-12-20 | T0.1 | Orchestrator | Approved | Committed selective feature build handoff snapshot as `a701ffeb4` on `main`. |
| 2026-12-20 | T0.2 | Orchestrator | Approved | Clean `x64 Debug` baseline build of 19 pure-C++ projects passed (exit code 0, 1m28s) with zero `.cs`/`.csproj` in `src/` and `tools/`. |
| 2026-12-20 | T1.1 | Orchestrator | Approved | Diff reviewed (`src/runner/` only, +358/-804). Verified `load_from_file_checked` returns empty `JsonObject{}` on missing file so `open_settings_window()` creates initial `settings.json`; `FileWatcher` uses 150ms trailing debounce, 500ms self-write suppression, weak_ptr lifetime safety, and main-thread dispatch. |
| 2026-12-20 | T1.2 | Orchestrator | Approved | Diff reviewed (`src/modules/ShortcutGuide/` only, +181/-55). Fixed `MSB8040`, toolset inheritance, `on_hotkey(WIN_KEY_HOLD_HOTKEY_ID)`, hook/handle cleanup, and resilient JSON parsing. |
| 2026-12-20 | T1.3 | Orchestrator | Approved | Wired `ShortcutGuide` V1 into `PowerToys.slnx` (21 projects). `x64 Debug` (21s, exit 0) and `x64 Release` (2m33s, exit 0) built cleanly. `vstest.console.exe` on `Runner.UnitTests.dll`: 61/63 passed (same 2 pre-existing `SettingsCliTests` ACL failures). Output check: all 3 module pairs + 13 SVGs present, 0 forbidden binaries in Debug/Release, 0 `.cs`/`.csproj` in `src/` and `tools/`. |
| 2026-12-20 | Policy | Orchestrator | Enforced | Locked target policy to Windows 11 (`10.0.22000.0` min, `10.0.26100.0` target) `x64` and `ARM64` only (`PTPLATFORM` MSBuild target, `build.ps1` guard, removed `Win32` configs from `logger.vcxproj` and `version.vcxproj`, updated manifest). |
| 2026-12-20 | T2.0 | Orchestrator | Approved | Extracted native C++ `AwakeModuleInterface`, `ColorPicker`, and binary icon/cursor assets from `main` (0 `.cs`/`.csproj`/`.xaml`). Authored `docs/specs/awake.md` and `docs/specs/color-picker.md`. |
| 2026-12-20 | T2.1 | Orchestrator | Approved | Reviewed `AwakeModuleInterface/dllmain.cpp` diff & `PowerStateWorker.cpp` (dedicated `SetThreadExecutionState` thread, manual-reset exit event, safe handle cleanup). `Awake.UnitTests`: 17/17 passed. |
| 2026-12-20 | T2.2 | Orchestrator | Approved | Reviewed `ColorPicker/dllmain.cpp` diff & `PickerOverlay.cpp` (direct exe launch, atomic hook/cursor `EmergencyRestore()`). `ColorPicker.UnitTests`: 13/13 passed. |
| 2026-12-20 | T2.3 | Orchestrator | Approved | Wired 6 projects into `PowerToys.slnx` (27 total). `x64 Debug` (21s, exit 0) & `x64 Release` (56s, exit 0) passed. Tests: Awake 17/17, ColorPicker 13/13, Runner 61/63 (2 pre-existing `SettingsCliTests` ACL failures). All assets & binaries verified; 0 forbidden binaries; 0 `.cs`/`.csproj`/`.xaml` in `src/` & `tools/`. |
| 2026-12-20 | TS.0 | Orchestrator | Approved | Added `imgui[win32-binding,dx11-binding]@1.92.7` to `vcpkg.json`, pre-installed into `vcpkg_installed\x64` (8.1s, exit 0), added MIT attribution in `NOTICE.md`, authored `docs/specs/settings-gui.md` & `docs/specs/runner-settings-integration.md`. |
| 2026-12-20 | TS.1 | Orchestrator | Approved | Verified `RenderUi()` & `ToggleModuleSlot()` in `src/settings-ui/SettingsUI/main.cpp` (exact `Main`/`About` menu bar, empty `LeftPanel`, 5×5 identical-size cells in `RightGridPanel`, live `WM_COMMAND 40008` reload, `WM_COMMAND 40001` close). `SettingsUI.UnitTests`: 9/9 passed. |
| 2026-12-20 | TS.2 | Orchestrator | Approved | Diff reviewed (`src/runner/` only, 6 files). Preserved `40001`/`40002`/`40003`/`40008`, added `40009` (`Edit settings.json`), `FindWindowW` focus/restore, `CreateProcessW --pid` launch with fallback. |
| 2026-12-20 | TS.3 | Orchestrator | Approved | Wired `SettingsUI` + `SettingsUI.UnitTests` into `PowerToys.slnx` (29 projects). `x64 Debug` (23s, exit 0) & `x64 Release` (50s, exit 0) passed. Tests: `SettingsUI` 9/9, `Awake` 17/17, `ColorPicker` 13/13, `Runner` 61/63. `PowerToys.Settings.exe` Release = 882,688 bytes; 0 `.cs`/`.csproj`/`.xaml`; no `imgui.ini`. |
| 2026-12-20 | T3.0 | Orchestrator | Approved | Extracted native C++ `powerpreview` and `FileExplorerDllExporter` from `main` (0 `.cs`/`.csproj`/`.xaml`). Authored `docs/specs/file-explorer-core-pdf.md` & `docs/specs/file-explorer-svg-markdown.md` (5 scoped handlers only; zero WebView2). |
| 2026-12-20 | T3.1 | Orchestrator | Approved | Verified 5 scoped CLSIDs in `FileExplorerDllExporter/dllmain.cpp`, 0 WebView2 source refs. WIC scaler handles `Windows.Data.Pdf` DPI scaling cleanly. `PdfHandlers.UnitTests`: 6/6 passed. |
| 2026-12-20 | T3.2 | Orchestrator | Approved | Direct2D 1.3 `ID2D1DeviceContext5` SVG + pure C++23 CommonMark/GFM parser & D2D/DWrite viewer. `SvgMarkdown.UnitTests`: 15/15 passed. |
| 2026-12-20 | T3.3 | Orchestrator | Approved | Wired 9 projects into `PowerToys.slnx` (38 total). `x64 Debug` (22s, exit 0) & `x64 Release` (1m10s, exit 0) passed. All 7 Phase 3 binaries verified in Debug & Release; 0 `.cs`/`.csproj`/`.xaml` in `src/` & `tools/`. |
| 2026-12-21 | T4.0 | Orchestrator | Approved | Extracted `PowerDisplayModuleInterface` & `PowerDisplay.ico` from `main` (0 `.cs`/`.csproj`/`.xaml`). Authored 3 Phase 4 specs (`power-display-engine.md`, `power-display-module-interface.md`, `power-display-ui.md`). |
| 2026-12-21 | T4.1 | Orchestrator | Approved | `PowerDisplayLib.lib` + `PowerDisplay.UnitTests` (14/14 passed incl. live `DiscoverMonitors(false)` smoke test). |
| 2026-12-21 | T4.2a | Orchestrator | Approved | `PowerDisplayModuleInterface` ATL-free, pipe-before-launch, overlapped `ConnectNamedPipe`/`WriteFile`, fixed `AutoDisable` detach race. |
| 2026-12-21 | T4.2b | Orchestrator | Approved | `PowerDisplay.exe` Win32 + DX11 + Dear ImGui `1.92.7` flyout UI, coalesced async worker, tray icon, 2.5s Identify overlays. |
| 2026-12-21 | T4.3 | Orchestrator | Approved | Wired 4 projects into `PowerToys.slnx` (42 total). `x64 Debug` (22s, exit 0) & `x64 Release` (1m1s, exit 0) passed; all 7 test suites green (only 2 pre-existing `SettingsCliTests` ACL failures); 0 ATL/`WinUI3Apps`/`Win32`/C#. |
