# Handoff to Orchestrator: Settings GUI v2 + 13-module roster

> **Historical (2026-12-21).** All of it was carried out, and later decisions changed some of it: there are now 14 modules, and a light color scheme. For the current state see [TASKBOARD.md](../../TASKBOARD.md) and [settings-gui-v2-ui.md](settings-gui-v2-ui.md).

**From:** the project owner, via a planning session (2026-12-21)
**To:** Orchestrator
**Primary input:** [settings-gui-v2-plan.md](settings-gui-v2-plan.md). Read all of it before acting; this note only adds context and lists the taskboard changes.

---

## 1. Context

### What happened
- The owner asked for a redesign of the native Dear ImGui Settings GUI (`PowerToys.Settings.exe`, shipped in `TS.1`). The full design is in `settings-gui-v2-plan.md`:
  - a Fallout-inspired, IP-safe "terminal" theme
  - a left panel that lists and rebinds shortcuts
  - a right panel with a 4×4 Android-style quick-settings grid: click toggles a module, right-click opens a context menu with `Go to settings`, and drag swaps tiles
  - per-module settings pages
  - sound effects synthesized in code
- **The module target changed from 8 to 13** (the owner's decision, matching the owner's uncommitted edit of `README.md`).

### Owner decisions (final unless the owner reopens them)
| Topic | Decision |
| --- | --- |
| Modules | **13**: Always On Top, Grab And Move, Shortcut Guide, Awake, Color Picker, File Explorer Add-ons, Power Display, Mouse Without Borders, **ZoomIt, Window Hopper, Peek, PowerRename, Image Resizer** |
| Theme | **Dark only** |
| Colour scheme | **Open.** The owner chooses it after the icons are approved (end of TS.5). Build all 3 candidate palettes until then. |
| Fonts | Embed Share Tech Mono and VT323 (SIL OFL 1.1) |
| Not-installed modules | Shown in the grid as **NOT INSTALLED** tiles |
| Sound | Yes. Synthesized at runtime, **no audio asset files**; on by default, with mute and volume controls |
| Icons | Generated **outside this repo by Antigravity** (Google image API), **not** by a worker subagent and **not** with Pixelorama. Workers receive the finished, post-processed PNG atlas plus its manifest. |

### Findings from the planning session (verified on `tailored`)
1. **Per-module settings never reach running modules.** `WM_COMMAND 40008` reloads only the general `settings.json`. The Runner still has `dispatch_received_json()` and `send_json_config_to_module()` (which calls `set_config`, then re-registers hotkeys) in `src/runner/settings_window.cpp`, but nothing feeds them any more. `settings-gui-v2-plan.md` §8 specifies a new `WM_COPYDATA` channel (TS.7). Hotkey rebinding and module pages won't apply live without it.
2. `src/runner/hotkey_conflict_detector.{h,cpp}` exists and could later answer conflict queries from the Settings UI (optional).
3. Upstream identifiers (from `main`, which only the Orchestrator may read). Confirm them while writing TS.4:
   - Window Hopper is upstream `AltWindowCycle`. Its `enabled` key is probably `AltWindowCycle`, and `src/modules/AltWindowCycle/` on `tailored` holds only `x64/` build leftovers.
   - `enabled` keys: ZoomIt `ZoomIt`, PowerRename `PowerRename`, Image Resizer `Image Resizer`. Check Peek's (`Peek`?).
   - Peek's UI is C#/WinUI, Image Resizer's is C#/WPF, and PowerRename's is WinUI3 XAML. **Each needs a native UI rewrite.** ZoomIt's source is already on `tailored` but isn't wired into the solution.
4. The working tree has **uncommitted owner changes**: `README.md` (modified) and the new files `docs/specs/settings-gui-v2-plan.md` and this handoff. Don't revert them. Commit the two `docs/specs/` files together with your taskboard update (`docs:` commit). Leave `README.md` to the owner unless the owner says otherwise.

---

## 2. Instructions: `TASKBOARD.md` update

### 2.1 Header and Operating Rules
- Change the intro line "tailored to 8 modules" → **13 modules**.
- Replace **"Kept modules (8)"** with **"Kept modules (13)"** and keep items 1–8 as they are. Append:
  9. ZoomIt (`ZoomIt`): native C++ (source on `tailored`, needs wiring + review)
  10. Window Hopper (`AltWindowCycle`): native C++ port
  11. Peek: native C++ port (native previewer UI replaces C#/WinUI)
  12. PowerRename: native C++ port (native UI replaces WinUI3 XAML; keep the shell extension + rename engine)
  13. Image Resizer: native C++ port (native UI replaces C#/WPF; keep the shell extension)
- Add a rule: **external asset producers.** Antigravity (outside this repo) produces the Settings GUI icon assets. Its deliveries are reviewed and committed by the Orchestrator and do **not** count against the 2-subagent concurrency cap.

### 2.2 New rows: Phase S v2 (Settings GUI v2)
Add them after `TS.3`. Mark the `TS.1` row's description as superseded in part by v2; don't change its status.

| ID | Phase | Title | Status | Owner | Scope / Dir | Spec | Deps |
| --- | --- | --- | --- | --- | --- | --- | --- |
| TS.4 | Phase S v2 | Spec pass: 13-module catalog, hotkey inventory, per-module settings schemas (from `main` `*Properties.cs`), split into worker specs | TODO | Orchestrator | `docs/specs/`, `TASKBOARD.md` | [settings-gui-v2-plan.md](settings-gui-v2-plan.md) | TS.3 |
| TS.5 | Phase S v2 | Icon assets (13 module + ~12 UI glyphs + app `.ico`) via Antigravity; post-processed 1-bit atlas + manifest; font files + `NOTICE.md`; **owner picks the colour scheme** | TODO | Antigravity (assets), Orchestrator (review/commit) | `src/settings-ui/SettingsUI/Resources/`, `NOTICE.md` | plan §2.3–2.4 | TS.4 |
| TS.6 | Phase S v2 | Refactor `main.cpp` + pure core: `JsonDoc`, `ModuleCatalog`, `Hotkey`, `GridLayout`, `SoundSynth`, module-settings writer, unit tests | TODO | Worker | `src/settings-ui/` | TBD (from TS.4) | TS.4 |
| TS.7 | Phase S v2 | Runner `WM_COPYDATA` JSON channel → `dispatch_received_json` (sender validation) | TODO | Worker | `src/runner/` | TBD (from TS.4) | TS.4 |
| TS.8 | Phase S v2 | UI: theme/fonts/icon atlas/CRT overlay, `SoundPlayer`, 4×4 status grid (toggle, context menu, drag-swap, keyboard), shortcut ledger (capture, conflicts), module pages | TODO | Worker | `src/settings-ui/` | TBD (from TS.4) | TS.5, TS.6, TS.7 |
| TS.9 | Phase S v2 | Integration review: Debug+Release builds, all tests, manual smoke checklist (plan §9) | TODO | Orchestrator | `PowerToys.slnx`, `x64/` | — | TS.8 |

Notes:
- TS.6 and TS.7 can run together (2 workers). TS.5 runs outside the cap, alongside them.
- TS.8 needs only the **final colour scheme token values**, not the scheme as such: all 3 palettes stay in code until the owner chooses, and then the unused ones may be removed. If TS.8 is too large for one run, split it into TS.8a (theme + grid + sound) and TS.8b (ledger + module pages).

### 2.3 New port phases for the 5 added modules
Add these **after Phase 5** and before the final end-to-end phase. Use the existing pattern: `Tn.0` spec draft from `main` (Orchestrator) → workers → `Tn.3` integration review. Suggested order, cheapest and most native first; adjust if you see reasons:

| Phase | Module | Why this position |
| --- | --- | --- |
| Phase 6 | **ZoomIt** | Native source already on `tailored`; mostly wiring, trimming, ARM64/Win11 policy review |
| Phase 7 | **Window Hopper** (`AltWindowCycle`) | Small native module upstream |
| Phase 8 | **PowerRename** | Native engine + shell extension exist; only the UI needs replacing (Win32/ImGui or D2D) |
| Phase 9 | **Image Resizer** | Native shell extension; the resize engine and UI need porting from C#/WPF (WIC) |
| Phase 10 | **Peek** | Largest: native previewer host + per-format previewers; reuse the Phase 3 preview handlers (SVG/MD/PDF) where possible |

- **Renumber the current `T6.1`** (end-to-end Release build + live smoke test) to the last phase (e.g. `T11.1`). Change its deps to the last port phase's integration review, and change its text from "all 8 modules" to "all 13 modules + Settings GUI v2".
- Each new module phase must also add its catalog entry, hotkey rows and settings schema in the Settings UI (`ModuleCatalog`); either include this in that phase's worker spec or add a small follow-up task. Until then the tile stays **NOT INSTALLED**.
- Each `Tn.0` spec should record the module's `enabled` key, DLL name, settings file property keys and default hotkeys, because Settings GUI v2 relies on them.

### 2.4 Review Log entry
Add a row:

| Date | Task | Reviewer | Outcome | Notes |
| --- | --- | --- | --- | --- |
| 2026-12-21 | Planning | Owner | Approved scope | Module target raised to 13; Settings GUI v2 plan accepted (`docs/specs/settings-gui-v2-plan.md`); dark only; colour scheme deferred until after icons; embedded OFL fonts; synthesized sound; icons produced by Antigravity. |

---

## 3. Things to keep in mind when writing the TS.6–TS.8 worker specs
- Workers must not read `main`. Copy into each spec every upstream fact they need: property keys, defaults, enabled keys.
- Keep the `TS.1` guarantees: single instance, `--pid`, terminate event, `settings.json` watcher with self-write suppression, atomic writes, `io.IniFilename = nullptr`, **idle CPU ≈ 0 %** (this now includes stopping the XAudio2 engine when idle), Win11 x64/ARM64 only, `/W4 /WX`, C++23.
- Layout state goes in `%LOCALAPPDATA%\TailoredPowerToys\SettingsUI\ui_state.json`, **not** `settings.json`, so the Runner's general-settings save doesn't drop it.
- IP guardrails (plan §2.1): no Fallout / Vault-Tec / RobCo / Pip-Boy / Vault Boy names, logos, fonts, sounds or likenesses, including in image-generation prompts.
- `SettingsUI.UnitTests` must change its constants from 5×5 / 25 / 8 to **4×4 / 16 / 13**.
