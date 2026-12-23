# Tailored PowerToys — Orchestrator Taskboard

Minimal, pure native C++ PowerToys (zero C# / zero .NET SDK) tailored to 14 modules, with a native Dear ImGui Settings GUI. All 14 modules are ported; the open work is below.

## Operating Rules

- **Target platform policy:**
  - **OS:** Windows 11 only (`WindowsTargetPlatformMinVersion = 10.0.22000.0`, `WindowsTargetPlatformVersion = 10.0.26100.0`). No Windows 10 compatibility shims or fallbacks in ported/new code.
  - **Architectures:** `x64` and `ARM64` only (enforced by `PTPLATFORM` in `Directory.Build.targets` and `tools/build/build.ps1`). All new/ported C++ code must remain ARM64-clean (no x86/x64-only intrinsics/asm or 32-bit pointer assumptions).
  - **Local host note:** Both `x64` and `ARM64` MSVC cross-compilation (`Hostx64\arm64` + `artifacts\vcpkg\ARM64`) are installed and verified on this host.
- **Branch isolation:**
  - `main` retains the full upstream reference repo (and handoff commit `a701ffeb4`). **Only the Orchestrator** reads `main` or upstream git history.
  - `tailored` holds **only** the minimal native C++ code needed for this project, plus `TASKBOARD.md` and `docs/specs/`.
  - **Subagents** work strictly inside `tailored`, must never inspect `main` or git history, and work solely from `tailored` files + Orchestrator-authored specs.
- **Concurrency cap:** Maximum **2** subagents running concurrently.
- **External asset producers:** Settings GUI v2 icon assets are authored programmatically as Bold Industrial Stencil SVGs in `src/settings-ui/SettingsUI/Resources/` (`build_icons.py`). Any external asset producer deliveries are reviewed and committed by the Orchestrator and do **not** count against the 2-subagent concurrency cap.
- **Build & test discipline:**
  - Concurrent workers compile only their assigned `.vcxproj` with `/p:BuildProjectReferences=false /p:SkipLongPathsCheck=true`.
  - Only the Orchestrator edits `PowerToys.slnx`, `TASKBOARD.md`, runs full-solution Debug/Release builds, runs `vstest.console.exe`, and commits atomically on `tailored`.
- **Settings GUI v2 module contract:** Every new module's `Tn.0` spec must record its `enabled` key, DLL name, settings file property keys, and default hotkeys. Each module phase wires its catalog entry, hotkey rows, and settings schema into `ModuleCatalog` (until then, its Settings GUI tile shows `NOT INSTALLED`).
- **Sound effects registry:** All UI/module sounds come from the shared synthesized sound library (`SoundSynth`/`SoundPlayer`; no audio files). Every SFX added or changed must be recorded in `docs/specs/sound-effects.md` with its **note(s) or chord** (scientific pitch + Hz), waveform/envelope sketch, length, and **trigger point** (module, event, code location). Reviews reject SFX not in the registry.
- **Visual identity:** Every window, settings and tools, follows [visual-identity.md](docs/specs/visual-identity.md) and uses the shared theme, fonts, sizes and widgets. Colours are Overseer dark or light, set once for all windows (default: same as Windows).
- **Later, not planned yet:** a setting to choose between colour families (Overseer, Graphite, Conifer, Bakelite; see [color-schemes.html](docs/specs/visual-identity/color-schemes.html)).
- **Kept modules (14):**
  1. Always On Top (`alwaysontop`) — native C++
  2. Grab And Move (`GrabAndMove`) — native C++
  3. Shortcut Guide (`ShortcutGuide`) — native C++/Dear ImGui guide for the focused app and Windows ([spec](docs/specs/shortcut-guide.md)); replaced the Direct2D V1
  4. Awake — native C++ port
  5. Color Picker — native C++ port
  6. File Explorer Add-ons — native C++ COM handlers scoped to SVG (preview + thumbnail), Markdown (preview), PDF (preview + thumbnail)
  7. Power Display — native C++ port
  8. Mouse Without Borders — native C++ port, wire-compatible with stock PowerToys MWB on other PCs
  9. ZoomIt (`ZoomIt`) — native C++ (Whisper dictation model stripped per owner request)
  10. Window Hopper (`AltWindowCycle`) — native C++ port
  11. Peek (`Peek`) — native C++ port (native previewer UI replaces C#/WinUI; reuse Phase 3 SVG/Markdown/PDF handlers where possible)
  12. PowerRename (`PowerRename`) — native C++ port (native UI replaces WinUI3 XAML; keep shell extension + rename engine)
  13. Image Resizer (`Image Resizer`) — native C++ port (native UI + WIC resize engine replace C#/WPF; keep shell extension)
  14. Display Toggle (`DisplayToggle`) — native C++ port of the owner's Rust utility [YongHee-Kim/DisplayToggle](https://github.com/YongHee-Kim/DisplayToggle) (PC Screen ⇄ Second Screen/Extend/Duplicate with verified switch + overlay + chimes)

---

## Open work

| ID | Title | Status | Scope | Notes |
| --- | --- | --- | --- | --- |
| TS.8b | Settings GUI: a settings page for each module | DEFERRED until the owner asks | `src/settings-ui/` | Until then, settings that aren't in the window are changed in the JSON files. Main UI is done ([spec](docs/specs/settings-gui-v2-ui.md)). |
| TS.9 | Settings GUI: manual smoke test | TODO | `src/settings-ui/` | DPI, sound, shortcut capture, color schemes, idle CPU ≈ 0%. The checklist in the [v2 plan](docs/specs/settings-gui-v2-plan.md) (§9) predates the current layout. |
| T11.1 | Live smoke test of all 14 modules with the Release build | TODO | repo-wide | All modules load, no error popups, settings changes reach running modules. Include the PowerRename and Image Resizer context menus, and the File Explorer handlers, whose logs moved to `LocalLow\TailoredPowerToys`. |
| T5.4 | Mouse Without Borders: test with stock PowerToys on a second PC | TODO | `src/modules/MouseWithoutBorders/` | Needs two physical PCs. |
| B-1 | Bug: some modules stay alive after TailoredPowerToys is closed | TODO | `src/modules/imageresizer/dll/`, `src/modules/powerrename/dll/`, `src/runner/` | Reported by the owner on 2026-12-23. Confirmed after a clean exit: `explorer.exe` still has `PowerToys.ImageResizerExt.dll` and `PowerToys.PowerRenameExt.dll` loaded, which locks the files and breaks the next Release build (`LNK1104`). No `PowerToys*` process was left in that check; if one is seen, add its name here. Check that every module process exits with the runner, and that Explorer can release the DLLs. Until then, the [release skill](.agents/skills/release-build/SKILL.md) moves the DLLs aside. |

## Known issues and limits

- **Runner tests:** `AtomicSavePreservesUnicodeContentsAndDestinationSecurity` and `AtomicSaveRetriesUnassignableOwnerWithoutDroppingAclOrLabel` fail on this PC because of file permissions (75/77 pass). `ZoomItAnimation` skips 2 upstream tests.
- **ARM64** is built and signed, but has never been run.
- **Release script:** `publish-release.ps1` doesn't sign the `.msix` packages (PowerRename and Image Resizer context menus). It also creates the tag before the automatic notes, so those notes list no changes; pass `-ReleaseNotes`.
- **Mouse Without Borders:** no service mode, one file per transfer, the local cursor is parked instead of hidden, and `ValidateRemoteMachineIP` and `SameSubnetOnly` are not enforced.

## Owner decisions

- **Settings folder:** `%LOCALAPPDATA%\TailoredPowerToys`, defined in `src/common/SettingsAPI/settings_root.h`. No migration; users copy their old files by hand.
- **Registry keys, the runner mutex and package names** stay the same as in stock PowerToys, so the two can't run together. The README says so.
- **Mouse Without Borders** supports only the current AES-GCM protocol of stock PowerToys, not the older AES-CBC one.

## Finished work

Phases 0–10, 12 and 13 and the Settings GUI main UI are done. Their task rows and the review log are in git: `git show 6fc0e2e7c:TASKBOARD.md`. The specs still use those task IDs.
