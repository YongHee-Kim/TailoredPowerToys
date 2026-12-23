# Plan: Settings GUI v2 — "Terminal" redesign (`TS.4`–`TS.9`)

> Status: **APPROVED design (icon deliverables committed)**. Owner decisions recorded 2026-12-21 (see §11): **Overseer** dark-only palette, **no CRT scanlines**, **programmatic Bold Industrial Stencil SVGs** with **Smooth Stencil** alpha atlases (`src/settings-ui/SettingsUI/Resources/`). Builds on (and partly supersedes) [settings-gui.md](settings-gui.md) (`TS.1`).
> Once `TS.4` completes, each task below is split into a self-contained worker spec in the style of the existing `docs/specs/*.md`.

> **2026-12-23:** the ledger, the 4×4 grid and the tile context menu described below were replaced by the Shortcut Guide layout. The current design is in [settings-gui-v2-ui.md](settings-gui-v2-ui.md) §7. A light color scheme was added as well ([visual-identity.md](visual-identity.md)). The roster below lists 13 modules; Display Toggle became the 14th, and all 14 are ported.

---

## 0. Summary of what changes vs. `TS.1`

| Area | `TS.1` (shipped) | v2 (this plan) |
| --- | --- | --- |
| Look & feel | Stock ImGui Dark/Light | **Overseer** dark-only industrial terminal theme, **no CRT scanlines** (original assets) |
| Sound | None | **Synthesized** UI sound effects, generated in code at startup, no audio files (§2.7) |
| Menu bar | `Main`, `About` | Same two top-level menus; `Main` gains an `Appearance` submenu |
| Left panel | Empty | **Shortcut ledger**: every hotkey owned by TailoredPowerToys, view + rebind + conflict check |
| Right panel | 5×5 grid, 8 modules, click toggles | **4×4 quick-settings grid** (Android status-bar style), 13 modules, icons, click toggles, right-click context menu, drag-to-swap |
| Module settings | None (edit JSON by hand) | **Per-module settings page**, reached from the tile context menu (`Go to settings`) |
| Runner channel | `WM_COMMAND 40008` (reload `settings.json`) | + `WM_COPYDATA` JSON channel so per-module settings and hotkeys apply live |

---

## 1. Module roster (from `README.md`) and grid layout

**Target: 13 modules** (owner decision, matches `README.md`). `TASKBOARD.md` still lists 8 and is updated in TS.4. The 5 modules not yet ported **are shown** as tiles marked **NOT INSTALLED** until they are ported. The grid has 16 cells, so 3 stay empty.

| # | Module | `enabled` key | Module DLL | Ported on `tailored`? |
| --- | --- | --- | --- | --- |
| 1 | Always On Top | `AlwaysOnTop` | `PowerToys.AlwaysOnTopModuleInterface.dll` | Yes |
| 2 | Grab And Move | `GrabAndMove` | `PowerToys.GrabAndMoveModuleInterface.dll` | Yes |
| 3 | Shortcut Guide | `Shortcut Guide` | `PowerToys.ShortcutGuideModuleInterface.dll` | Yes |
| 4 | Awake | `Awake` | `PowerToys.AwakeModuleInterface.dll` | Yes |
| 5 | Color Picker | `ColorPicker` | `PowerToys.ColorPicker.dll` | Yes |
| 6 | File Explorer Add-ons | `File Explorer` | `PowerToys.powerpreview.dll` | Yes |
| 7 | Power Display | `PowerDisplay` | `PowerToys.PowerDisplayModuleInterface.dll` | Phase 4 |
| 8 | Mouse Without Borders | `MouseWithoutBorders` | `PowerToys.MouseWithoutBordersModuleInterface.dll` | Phase 5 |
| 9 | ZoomIt | `ZoomIt` | `PowerToys.ZoomItModuleInterface.dll` | Source dir present, not wired |
| 10 | Window Hopper | `AltWindowCycle` *(check on `main`)* | TBD | No (only `x64/` build leftovers) |
| 11 | Peek | `Peek` *(check)* | TBD | No (upstream UI is C#/WinUI: needs a full native port) |
| 12 | PowerRename | `PowerRename` | TBD | No (upstream UI is WinUI3 XAML: needs a native UI) |
| 13 | Image Resizer | `Image Resizer` | TBD | No (upstream UI is C#/WPF: needs a native port) |

**Default 4×4 layout** (the user can rearrange it; the order is saved):

```
┌───────────────┬───────────────┬───────────────┬───────────────┐
│ Always On Top │ Grab And Move │ Shortcut Guide│ Awake         │
├───────────────┼───────────────┼───────────────┼───────────────┤
│ Color Picker  │ File Explorer │ Power Display │ Mouse w/o B.  │
├───────────────┼───────────────┼───────────────┼───────────────┤
│ ZoomIt        │ Window Hopper │ Peek          │ PowerRename   │
├───────────────┼───────────────┼───────────────┼───────────────┤
│ Image Resizer │   (empty)     │   (empty)     │   (empty)     │
└───────────────┴───────────────┴───────────────┴───────────────┘
```

---

## 2. Visual identity: "Terminal" theme

> **Replaced on 2026-12-23** by [visual-identity.md](visual-identity.md). The palette, fonts, icons and IP rules stayed. Capital labels, bracketed actions, `ONLINE` / `OFFLINE`, tiles and glow did not. This section is kept as history; only §2.7 (sound engine) is still current.

### 2.1 Direction
Retro-futurist 1950s/2070s computer terminal: phosphor glow on near-black, CRT scanlines, monospace upper-case labels, bracketed actions (`[ ONLINE ]`), chunky pixel-art icons. **Inspired by** the Fallout look; it copies none of its assets.

**IP guardrails (hard rules):** no Vault Boy or other characters, no Vault-Tec / RobCo / Pip-Boy names or logos, no fonts taken from the games, no sounds sampled from or imitating the games, no screenshots. Every icon and string is original. A made-up in-universe brand works well for flavour text, e.g. **"TAILOR-TEC INDUSTRIES — UNIFIED UTILITY TERMINAL"** on the About screen and the boot splash.

### 2.2 Colour tokens
Each palette is one table of named tokens in `Theme.h`, so code never contains a raw hex value.

**Colour scheme: Overseer (locked 2026-12-21).** Single dark-only palette; remove the multi-palette switcher and candidate palettes from production code. Historical candidate palettes (Phosphor Green, Amber) are preserved below only for reference.

| Token | **Overseer (locked)** | *Phosphor Green (dropped)* | *Amber (dropped)* | Used for |
| --- | --- | --- | --- | --- |
| `bg.void` | `#08111F` | `#050A06` | `#0A0602` | Window clear colour |
| `bg.panel` | `#0E1B30` | `#0A140C` | `#140C04` | Panel fill |
| `bg.raised` | `#152742` | `#102016` | `#20140A` | Hovered rows, OFF tiles |
| `line.dim` | `#2C4A78` | `#1F5C33` | `#5C3D12` | Borders, grid lines, separators |
| `fg.mid` | `#8FA8CC` | `#3FA35F` | `#B07A20` | Secondary text, OFF icons |
| `fg.primary` | `#F5C518` | `#41FF7A` | `#FFB000` | Primary text, ON tile fill, focus ring |
| `fg.hot` | `#FFF1B0` | `#B8FFCC` | `#FFE2A0` | Hover glow, active capture |
| `state.warn` | `#FF9F43` | `#FFB642` | `#FF7A3D` | Conflicts, "not installed" |
| `state.error` | `#FF5A4D` | `#FF4A3D` | `#FF4A3D` | Failed write, hard conflicts |

Rules:
- Text contrast ≥ 4.5:1 against its background. `line.dim` is only for decoration, never for text.
- Monochrome first: state is shown by **fill vs. outline and wording**, never by colour alone.
- **Dark only** (owner decision; **replaced on 2026-12-23** by Overseer dark and light, see [visual-identity.md](visual-identity.md#3-colour)). The theme does not follow the Windows light/dark setting. The window is always dark and the titlebar is always `DWMWA_USE_IMMERSIVE_DARK_MODE=1`. `DWMWA_CAPTION_COLOR` and `DWMWA_BORDER_COLOR` are set to `bg.void` and `line.dim` so the Win11 frame matches. (The `TS.1` light/dark sync is removed.)

### 2.3 Typography
Both fonts are **embedded** (owner decision; about 100 KB added to the exe).

- **Primary font:** *Share Tech Mono* (SIL OFL 1.1), embedded as `RCDATA` and loaded with `AddFontFromMemoryTTF` (`FontDataOwnedByAtlas = false`). Add its licence to `NOTICE.md`.
- **Display font (headers, boot splash):** *VT323* (SIL OFL 1.1), embedded the same way. Add its licence to `NOTICE.md`.
- **Fallback:** merge `segoeui.ttf` and `malgunbd.ttf`/`malgun.ttf` (`MergeMode = true`) so non-Latin app names, e.g. in excluded-app lists, still render. ImGui 1.92's dynamic font atlas loads glyphs on demand, so no glyph-range tables are needed.
- Scale: base 15 px × DPI, headers 20 px × DPI. Labels are upper case in the UI layer; data such as app names and paths keeps its case.

### 2.4 Iconography
- **Style (locked 2026-12-21):** original **Bold Industrial Stencil** vector icons (`viewBox="0 0 64 64"`, bold 45° chamfers, deliberate stencil bridge gaps, zero `<mask>`/`<filter>`/`<text>`), rendered as **Smooth Stencil** anti-aliased alpha masks (not 1-bit pixel-snapped).
- **Generation pipeline:** authored programmatically as clean SVGs under `src/settings-ui/SettingsUI/Resources/svg/` and rasterized by `src/settings-ui/SettingsUI/Resources/build_icons.py` using headless Chrome/Edge + Pillow (modeled on `YongHee-Kim/DisplayToggle/assets/build_icon.py`). Image-API generation hit quota limits after the style pilot; the programmatic SVG pipeline replaced it with exact geometric consistency and instant regeneration.
  - **IP-safe rule:** no game/brand characters, names, or logos.
- **Outputs (`src/settings-ui/SettingsUI/Resources/`):**
  - `icons@2x.png` (`512×256` RGBA, `64×64` cells, **primary**) and `icons@1x.png` (`256×128` RGBA, `32×32` cells) — pure `#FFFFFF` with smooth alpha
  - `icons.json` manifest (`cols: 8`, `rows: 4`, `cellSize: 32`, `cellSize2x: 64`, `smoothAlpha: true`, `palette: "overseer"`, `scanlines: false`, cell coords, optional `accent` layer metadata)
  - `app_icon.png` (`256×256`) and multi-resolution `PowerToys.Settings.ico` (`16, 20, 24, 32, 40, 48, 64, 96, 128, 256` px)
  - Full inventory & contract documented in `src/settings-ui/SettingsUI/Resources/README.md`
- **Loading:** embed the atlas as `RCDATA` → decode with **WIC** (no new vcpkg dependency) → one `ID3D11ShaderResourceView`.
- **Rendering:** draw with `ImDrawList::AddImage` and **standard linear filtering** (`D3D11_FILTER_MIN_MAG_MIP_LINEAR`, no point-sampler callback needed) with **tint = palette token**.
  - **2-pass accent layer:** if an icon entry in `icons.json` defines `"accent"` (currently `color_picker` → slot `25` `color_picker_accent`), draw the accent cell on top at the same rect tinted to `colorOn` (`#005CE6` on gold ON tiles) or `colorOff` (`#38B6FF` on navy OFF tiles).
- **Module icons (original motifs, revised 2026-12-21):**

| Module | Motif |
| --- | --- |
| Always On Top | Rear window + front window + upright stencil thumbtack |
| Grab And Move | Window title bar gripped by chunky industrial hand |
| Shortcut Guide | `[Shift]` (`⇧`) above `[C][A]` + `+` + large `?` |
| Awake | Forcibly-open bloodshot eye with mechanical lid clamps |
| Color Picker | Continuous-line spoid (eyedropper) outline + **blue** droplet accent layer |
| File Explorer Add-ons | Utility folder with octagonal magnifier lens |
| Power Display | Segmented CRT monitor with octagonal sun and 8 brightness rays |
| Mouse Without Borders | Twin monitors linked by a thin T-shaped connector line to a large mouse below |
| ZoomIt | Segmented octagonal magnifier with `+` crosshair |
| Window Hopper | Two windows with overhead hop-arch arrow |
| Peek | 4 viewfinder corner brackets framing a simple dog-eared file card (no eye) |
| PowerRename | Pointed inventory tag with eyelet and I-beam text cursor |
| Image Resizer | Picture frame with mountain and diagonal double-headed resize arrow |

- **UI glyphs (same atlas, indices `13..24`):** gear, keycap, warning triangle, lock, drag grip (⋮⋮), back chevron, check, cross, generic 3-blade safety trefoil, folder, reset, sound.

### 2.5 Motion (No CRT Scanlines)
- **Scanlines: removed / off** (owner decision 2026-12-21). Render a crisp, clean Overseer surface with no horizontal scanline overlay.
- Glow: hovered or ON elements may use a subtle 2–3 px outer rect in `fg.primary` at 25 % alpha.
- Boot splash (optional, **off by default**): about 600 ms of typed-out header lines on first launch. Any key or click skips it.
- **The idle CPU budget from `TS.1` must hold:** no continuous flicker or animation. Animations only run while the user interacts (hover fade, toggle "power-on" sweep of about 150 ms) and stop on their own. Honour `SPI_GETCLIENTAREAANIMATION` (reduce motion): if it is off, all transitions are instant.

### 2.6 Copy / voice
Short terminal-style labels: `ONLINE` / `OFFLINE`, `NOT INSTALLED`, `[ GO TO SETTINGS ]`, `> PRESS NEW SHORTCUT_`, `CONFLICT: USED BY ZOOMIT`. Keep the jokes to flavour text (About, splash); functional text stays plain.

### 2.7 Sound effects (synthesized, no assets)
Owner decision: UI sounds are **generated in code** from oscillators. The repo has **no audio files** and nothing is sampled. The sounds are original and must not imitate recognisable game sound effects.

**Engine**
- `SoundSynth` (**pure** C++, testable): renders mono 48 kHz `float` buffers from small data "recipes". Building blocks:
  - oscillators: sine, square (variable pulse width), triangle, saw, and noise (a seeded LFSR, so output is deterministic)
  - an ADSR envelope and a pitch sweep (start → end Hz, linear or exponential)
  - effects: one-pole low-pass/high-pass, bit-crush and sample-rate reduction for the lo-fi "terminal speaker" feel, tremolo, and a short comb echo
  - layering of up to 4 voices per recipe, and a mandatory 2 ms fade-in/out so sounds never click at the edges
- All recipes are rendered **once at startup** into cached buffers. Every sound is under 1 s, about 200 KB in total, in a few ms.
- `SoundPlayer` (Win32): **XAudio2** (`xaudio2.lib`, part of Windows 11 on x64 and ARM64, no new dependency), with a pool of 4 source voices and a master voice.
  - **Idle CPU:** XAudio2's engine thread costs CPU while running. Call `StopEngine()` after 2 s with no sound and `StartEngine()` on the next play, so the `TS.1` idle budget holds.
  - If no audio device is present or creation fails, log it once and run silently. Re-create on `AUDCLNT_E_DEVICE_INVALIDATED` (headphones unplugged).

**Sound set**

| Event | Recipe sketch | Length |
| --- | --- | --- |
| Tile ON | relay click (8 ms noise burst) + rising square blip 440→880 Hz, bit-crushed | ~100 ms |
| Tile OFF | relay click + falling square 660→220 Hz, low-passed | ~120 ms |
| Hover over tile / menu item | very quiet 2 kHz tick, rate-limited to 1 per 60 ms | ~12 ms |
| Context menu open | filtered noise swish + 1.2 kHz chirp | ~50 ms |
| Drag pick-up | low 120 Hz sine thunk + click | ~60 ms |
| Drop / swap | two relay clicks 30 ms apart | ~70 ms |
| Shortcut capture start | three rising terminal beeps | ~180 ms |
| Shortcut saved | two-note confirm chime (major third) | ~160 ms |
| Cancel / clear | short descending square | ~80 ms |
| Error / conflict | 110 Hz square buzz with tremolo | ~250 ms |
| Boot splash (only when the splash is on) | soft CRT power-on hum swelling in, plus a typing tick per character | ~600 ms |

**Rules**
- Play sounds only for **direct user actions**. External changes (watched `settings.json` reloads, Runner events) are silent.
- Never more than 4 sounds at once; a new sound steals the oldest voice.
- Settings live in `ui_state.json`: `sound` (default **on**) and `volume` (0–100, default 50). Both are in `Main ▸ Appearance`.

---

## 3. Window and menu bar

- Window class, single instance, DPI, `--pid`, terminate event, `settings.json` watcher and DX11 loop: **unchanged from `TS.1`**.
- Default size ~`1100×720` (DPI-scaled), min `820×560`, so the left ledger and a 4×4 grid both stay usable.
- Menu bar (top-level items still **only** `Main` and `About`):
  - **Main**
    - `Open settings.json`
    - `Open settings folder`: opens `%LOCALAPPDATA%\TailoredPowerToys\` in Explorer
    - `Appearance ▸` `☐ Boot splash`, separator, `☐ Sound effects`, `Volume` slider *(palette switcher and scanlines toggle dropped — Overseer dark-only, no scanlines)*
    - `Reset grid layout`
    - separator
    - `Close PowerToys`
  - **About**: the `About` modal, re-skinned as a terminal readout with TAILOR-TEC flavour (version, target, `N / 13 installed`, Dear ImGui credit and font licences).

**Body layout**
```
┌──────────────────────── menu bar ────────────────────────────┐
│ ┌── SHORTCUT LEDGER ─────────┐ ┌── STATUS ─────────────────┐ │
│ │ [filter______]  ⚠ 1 conflict│ │  ▣  ▣  ▣  ▣               │ │
│ │ ALWAYS ON TOP               │ │  ▣  ▣  ▣  ▣   4×4 tiles   │ │
│ │  Pin window   [WIN+CTRL+T] │ │  ▣  ▣  ▣  ▣               │ │
│ │  Opacity +    [WIN+CTRL+=] │ │  ▣  ·  ·  ·               │ │
│ │ COLOR PICKER ...            │ │                           │ │
│ └─────────────────────────────┘ └───────────────────────────┘ │
└──────────────────────────────────────────────────────────────┘
```
- Left panel width: ~38 % of the viewport, clamped to `[320, 520]` × DPI, with a draggable splitter (width saved in the UI state file).
- Right panel: **either** the status grid **or** one module's settings page (see §6), with a breadcrumb `STATUS ▸ ALWAYS ON TOP` and `[ < BACK ]` (Esc / mouse back button).

---

## 4. Left panel: Shortcut ledger

### 4.1 Contents
One row per hotkey that TailoredPowerToys registers. Rows are grouped under the module header (module icon and ON/OFF pip). The table has these columns:

| Column | Content |
| --- | --- |
| Action | Human label (e.g. "Pin / unpin window") |
| Shortcut | Keycap chips `[WIN] [CTRL] [T]`, or `— unassigned —` |
| State | Blank / `⚠ CONFLICT` / `MODULE OFF` (row dimmed) / `NOT INSTALLED` (row read-only) |

**Hotkey inventory** (defaults; property names are the module's own `properties` keys in `%LOCALAPPDATA%\TailoredPowerToys\<ModuleKey>\settings.json`, value shape `{win, ctrl, alt, shift, code}`):

| Module | Property | Action | Default |
| --- | --- | --- | --- |
| Always On Top | `hotkey` | Pin / unpin window | Win+Ctrl+T |
| Always On Top | `increase-opacity-hotkey` | Increase opacity | Win+Ctrl+= |
| Always On Top | `decrease-opacity-hotkey` | Decrease opacity | Win+Ctrl+- |
| Color Picker | `ActivationShortcut` | Pick a colour | Win+Shift+C |
| Shortcut Guide | `open_shortcutguide` | Open guide | Win+Shift+/ |
| Shortcut Guide | `use_legacy_press_win_key_behavior` | *Hold Win* (bool toggle row, not a chord) | off |
| Grab And Move | `ModifierKey` | Drag modifier (enum: Alt / Win) | Alt |
| Grab And Move | `oppositeResizeModifier` | Opposite-resize modifier (enum: Ctrl / Shift / Off) | Ctrl |
| Power Display | `activation_shortcut` *(check)* | Open flyout | Win+Ctrl+Shift+P |
| Mouse Without Borders | `ToggleEasyMouseShortcut` | Toggle Easy Mouse | Win+Ctrl+Alt+E |
| Mouse Without Borders | `LockMachineShortcut` | Lock all machines | Win+Ctrl+Alt+L |
| Mouse Without Borders | `ReconnectShortcut` | Reconnect | Win+Ctrl+Alt+R |
| Mouse Without Borders | `Switch2AllPCShortcut` | Switch to all-PC mode | unassigned |
| ZoomIt | toggle / live-zoom / draw / record / snip / snip-save / snip-OCR / panorama / break / demo-type / mirror | 11 actions | Ctrl+1 … Ctrl+9 family |
| Window Hopper | `NextWindowShortcut` / `PreviousWindowShortcut` | Next / previous window | Alt+\` / Alt+Shift+\` |
| Peek | `ActivationShortcut` | Peek selected file | Ctrl+Space |
| Awake, File Explorer, PowerRename, Image Resizer | — | *(no hotkeys; the module header shows "no shortcuts")* | — |

Rows whose property name is marked *(check)* are confirmed against the module's port spec when that module lands. The ledger is **catalog-driven** (`ModuleCatalog`, §7), so a module joins the ledger by adding its table rows.

Modifier-only bindings (Grab And Move, "hold Win") are a separate row kind (`Enum` / `Bool`) and use a dropdown or checkbox, not the chord recorder.

### 4.2 Rebinding flow
1. Click the shortcut cell, or focus it and press Enter. The row enters **capture** mode: the cell shows `> PRESS NEW SHORTCUT_` with a blinking block cursor (the blink stops after 10 s to keep idle CPU at zero).
2. While capturing, a `WH_KEYBOARD_LL` hook is **installed only for the capture**. It swallows keystrokes so `Win+…` chords don't reach the shell, and builds `{win, ctrl, alt, shift, code}`. The hook is removed on commit, cancel, focus loss, or after a 15 s timeout.
3. Rules: there must be ≥1 modifier plus a non-modifier key (except for keys that are allowed alone: F13–F24). `Esc` cancels, `Backspace` / `Delete` clears to *unassigned*.
4. **Conflict check** before committing:
   - *Internal:* the same chord used by another ledger row → `⚠ CONFLICT: USED BY <module/action>`. Committing is still allowed but highlighted. The header shows a count, e.g. "⚠ 1 conflict", and clicking it filters the list.
   - *System:* probe with `RegisterHotKey(nullptr, id, …)` + `UnregisterHotKey`. On failure → `⚠ IN USE BY ANOTHER APP` (warn, allow). *(Optional later: ask the Runner's existing `hotkey_conflict_detector` over the new IPC channel instead of probing locally.)*
5. Commit: write the module's settings file atomically (§7.1), then send the Runner a `powertoys` IPC message so `set_config` + `update_hotkeys()` run **live** (§8).
6. Per-row context menu: `Reset to default`, `Clear`, `Go to module settings`.

### 4.3 Filter and keyboard use
- A filter box at the top matches the action label, module name **or** chord text (`ctrl+1`).
- Up/Down move between rows, Enter rebinds, Del clears, Ctrl+F focuses the filter.

---

## 5. Right panel: Status grid (4×4 quick settings)

### 5.1 Geometry
- `kGridRows = 4`, `kGridCols = 4`, `kGridSlotCount = 16`.
- Cells keep `TS.1`'s rule that **all cells are the same size**: `cell = floor((avail - spacing*3) / 4)` per axis. Tiles are **square** (`side = min(cellW, cellH)`) and centred, as on Android, with a minimum side of 88 px × DPI. If the panel is too small, the grid scrolls instead of squashing.

### 5.2 Tile anatomy and states
```
┌──────────────┐   ON:  filled fg.primary, icon + text in bg.void, glow
│     ▟▙        │   OFF: bg.raised fill, 1px line.dim border, icon/text fg.mid
│    ICON       │   NOT INSTALLED: dashed border, icon at 35%, caption in state.warn
│ ALWAYS ON TOP │   PENDING (write in flight / write failed): corner pip, error
│   [ ONLINE ]  │        → state.error border + tooltip with the reason
└──────────────┘   FOCUSED (keyboard): 2px fg.hot focus ring
```
- Hover tooltip: module description, shortcut summary (from the ledger), and the install state.
- An empty slot is a faint dotted outline. It is a drop target only; it has no click action.

### 5.3 Interactions
| Input | Action |
| --- | --- |
| **Left click** (release without drag) | Toggle enabled. Flow as in `TS.1`: re-read `settings.json` → `ToggleModuleInJson` → mark self-write → `WriteFileUtf8Atomic` → `WM_COMMAND 40008` to the Runner. **NOT INSTALLED** tiles don't toggle; the click shows a toast `MODULE NOT INSTALLED`. |
| **Right click** / Shift+F10 / Menu key | Context menu (below) |
| **Double click** | Same as `Go to settings` |
| **Drag** (past ImGui's drag threshold) | Pick up the tile; dropping on another cell **swaps** them (an empty cell = move). |
| Arrow keys | Move focus between cells |
| Space / Enter | Toggle the focused tile |
| Ctrl + Arrow | Swap the focused tile with its neighbour (keyboard version of drag) |

**Context menu** (`ImGui::BeginPopupContextItem`):
- `[ GO TO SETTINGS ]` *(required; the first item, in bold)* → opens the module page (§6)
- `Turn on` / `Turn off`
- `Show shortcuts`: filters the left ledger to this module and scrolls to it
- separator
- `Move to ▸` a 4×4 mini-picker (an alternative to dragging)
- `Reset position`
- separator
- `Open module log folder` (`%LOCALAPPDATA%\TailoredPowerToys\<ModuleKey>\Logs`, if present)

**Telling click from drag.** Do not toggle on `IsItemClicked()`, because that fires on mouse press. Use an `InvisibleButton` per tile and track the drag yourself:
- `BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip)` with payload `"TPT_TILE"` = `int slotIndex`. While it is active, draw a translucent "ghost" copy of the tile under the cursor via `GetForegroundDrawList()`, and highlight the hovered target cell with a dashed `fg.hot` outline.
- Toggle only when the button reports *pressed on release* **and** no drag source was active during that press. Keep a per-frame `draggedThisPress` flag that is set when `BeginDragDropSource` returns true.
- `BeginDragDropTarget` on **every** cell, empty ones included; on `AcceptDragDropPayload("TPT_TILE")` → `GridLayout::Swap(a, b)` → save the layout (debounced 300 ms).
- Dropping on its own cell or outside the grid does nothing.

### 5.4 Saving the layout
Use a **separate UI-state file**, `%LOCALAPPDATA%\TailoredPowerToys\SettingsUI\ui_state.json`, not `settings.json`. That keeps the Runner's general-settings save from wiping it and avoids Runner reloads on every drag.

```json
{
  "version": 1,
  "grid": ["AlwaysOnTop","GrabAndMove","Shortcut Guide","Awake",
           "ColorPicker","File Explorer","PowerDisplay","MouseWithoutBorders",
           "ZoomIt","AltWindowCycle","Peek","PowerRename",
           "Image Resizer","","",""],
  "palette": "overseer",
  "scanlines": false,
  "bootSplash": false,
  "sound": true,
  "volume": 50,
  "leftPanelWidth": 420
}
```
Loading is self-healing: unknown keys are dropped, duplicates are removed, missing modules fill the first empty slots, and a wrong length is padded or truncated to 16.

---

## 6. Per-module settings page (`Go to settings`)

- It replaces the grid in the right panel. The left ledger stays visible and is **auto-filtered** to the module, which is the natural place to edit its hotkeys.
- Header: large icon, name, ON/OFF switch (same toggle logic as the tile), install state, and `[ < BACK ]`.
- Body: **schema-driven**. Each module declares a `std::span<const SettingDescriptor>`, and one generic renderer draws every type:

```cpp
enum class SettingKind { Bool, Int, Float, Enum, String, Path, Color, Hotkey, StringList, Header, Note };
struct SettingDescriptor {
    std::wstring_view key;        // property key inside "properties"
    std::wstring_view label;      // UI label
    std::wstring_view help;       // tooltip / caption
    SettingKind kind;
    double minV = 0, maxV = 0, step = 1;        // Int/Float
    std::span<const EnumOption> options = {};    // Enum
    JsonDefault def;                              // default value
};
```
- Edits are **debounced** (400 ms after the last change, or on focus loss for text) → atomic write → IPC `powertoys` message (§8). An inline `SAVED` / `FAILED` stamp shows the result.
- Per-page actions: `Reset module to defaults` (with confirmation), `Open module settings.json`.
- **Property inventory per module** is a sub-task of that module's TS task (§10). Pull the full property list for each module from its `*Properties.cs` on `main` (Orchestrator-only) into the spec. Ported modules first: Always On Top (frame colour/thickness, sound, excluded apps, rounded corners, …), Awake (mode / timed / expiry / keep display on), Color Picker (formats, editor, activation behaviour), Grab And Move (modifier, resize modifier, excluded apps), Shortcut Guide (theme, opacity, press time, excluded apps), File Explorer (per-handler preview/thumbnail toggles: SVG, Markdown, PDF).

---

## 7. Code architecture (`src/settings-ui/SettingsUI/`)

`TS.1`'s `main.cpp` (1,123 lines) is split up. Pure logic stays free of ImGui, Win32 UI and WinRT, so it can be unit-tested.

| File | Kind | Responsibility |
| --- | --- | --- |
| `App.{h,cpp}` | Win32/DX11 | Window, device, swapchain, message loop, idle throttling (moved out of `main.cpp`) |
| `main.cpp` | Win32 | `wWinMain`: single instance, args, `App::Run()` |
| `Theme.{h,cpp}` | ImGui | Palette tokens, `ApplyStyle(palette, dpi)`, CRT overlay, DWM frame colours |
| `Fonts.{h,cpp}` | ImGui | Embedded font loading and fallback merge |
| `IconAtlas.{h,cpp}` | DX11/WIC | Atlas decode, SRV, point-sampler callback, `DrawIcon(id, rect, tint)` |
| `ModuleCatalog.{h,cpp}` | **pure** | The 13 module descriptors: key, name, DLL, icon id, hotkey rows, settings schema |
| `JsonDoc.{h,cpp}` | **pure** | The existing RFC-8259 parser/serializer from `SettingsModel.cpp`, generalised: get/set at a path, preserve unknown keys |
| `SettingsModel.{h,cpp}` | **pure** | Keeps `ApplyEnabledStatesFromJson`, `ToggleModuleInJson`, file I/O; adds `ReadModuleSettings`, `WriteModuleProperty` |
| `Hotkey.{h,cpp}` | **pure** | `HotkeyChord` value type, to/from JSON, `ToDisplayString()`, VK name table, validation, conflict search |
| `GridLayout.{h,cpp}` | **pure** | 16-slot order, `Swap`, `Move`, `Normalize`, to/from `ui_state.json` |
| `RunnerLink.{h,cpp}` | Win32 | `40008` / `40001` commands + the new `WM_COPYDATA` JSON sender |
| `HotkeyCapture.{h,cpp}` | Win32 | Scoped `WH_KEYBOARD_LL` capture session |
| `SoundSynth.{h,cpp}` | **pure** | Oscillators, envelopes, filters, recipe table → `float` PCM buffers |
| `SoundPlayer.{h,cpp}` | Win32 | XAudio2 voice pool, engine start/stop for idle CPU, device-loss recovery |
| `Views/MenuBar.cpp`, `Views/ShortcutLedger.cpp`, `Views/StatusGrid.cpp`, `Views/ModulePage.cpp`, `Views/AboutModal.cpp` | ImGui | Rendering only; they read and change an `AppState` |
| `Resources/` | assets | `icons@1x.png`, `ShareTechMono-Regular.ttf`, `VT323-Regular.ttf`, `.rc` entries, `PowerToys.Settings.ico` (upstream PowerToys icon + tape-measure overlay) |

### 7.1 Writing per-module settings
- Path: `%LOCALAPPDATA%\TailoredPowerToys\<ModuleKey>\settings.json`. Create the folder if needed.
- If the file is missing, start from `{"name":"<ModuleKey>","version":"1.0","properties":{}}` and write only the touched property, so module-side defaults still apply to everything else.
- Every write is read → patch → `WriteFileUtf8Atomic`, preserving all unrelated keys (same fidelity rule as `ToggleModuleInJson`).
- Add a second `FileWatcher` per **open** module page, so external edits refresh the page (same 500 ms self-write suppression).

---

## 8. Runner integration (`src/runner/`, separate task)

Today `40008` only reloads **general** `settings.json`, so module `set_config` / `update_hotkeys` never run when module settings change. The Runner already has `dispatch_received_json()` (handles `general`, `module_status`, `powertoys`) and `send_json_config_to_module()` (calls `set_config` + re-registers hotkeys), but nothing feeds it any more.

**Add:** a `WM_COPYDATA` handler on the `PToyTrayIconWindow`:
- `dwData = 0x54505431` (`'TPT1'`), `lpData` = UTF-16 JSON, `cbData` ≤ 1 MiB.
- Accept only senders whose process image is `PowerToys.Settings.exe` from the Runner's own directory. Check with `GetWindowThreadProcessId` on the `wParam` HWND → `QueryFullProcessImageNameW`.
- Copy the payload → `receive_json_send_to_main_thread()` (exists) → `dispatch_received_json()`.
- Message shapes the Settings UI sends:
  - `{"powertoys": {"<ModuleKey>": { ...full module settings object... }}}`: after a hotkey or module-settings change
  - `{"module_status": {"<ModuleKey>": true|false}}`: optional faster path for tile toggles (the `40008` path stays as a fallback)
- Optional later: `{"hotkey_conflicts_query": …}` → reply via `WM_COPYDATA` to the Settings window using the existing `hotkey_conflict_detector`.

---

## 9. Tests (`SettingsUI.UnitTests`)

Update existing tests for 4×4 / 16 / 13 modules. Add:
- **Catalog:** 13 entries; unique keys, DLL names and icon ids; every hotkey row has a valid default.
- **GridLayout:** swap (both orders), move to empty, self-drop no-op, `Normalize` (duplicates, unknown keys, missing modules, short and long arrays), JSON round-trip.
- **Hotkey:** JSON ↔ chord round-trip, display strings (`WIN+CTRL+T`, OEM keys `=`/`-`/`` ` ``/`/`), validation rules, internal conflict detection (ignores unassigned and same-row).
- **Module settings writer:** patching one property keeps all other properties and top-level keys; missing file → minimal skeleton; malformed file → skeleton plus a logged warning.
- **JsonDoc:** existing fidelity tests, plus nested path set/get.
- **SoundSynth:** every recipe renders to its expected length; peak ≤ 1.0 (no clipping); first and last 2 ms fade to ~0; no DC offset above a small epsilon; identical output on two renders (seeded noise).
- **Runner (separate):** `WM_COPYDATA` sender validation (reject foreign process, oversize, bad `dwData`).

Manual smoke checklist: DPI 100/150/200 %, all palettes, drag-swap with mouse, swap with Ctrl+arrows, the right-click menu on every tile, rebinding `Win+…` while Explorer is focused behind, every sound plays and mute/volume work, no crash with the audio device disabled or unplugged mid-run, idle CPU ≈ 0 % after 5 s untouched (XAudio2 engine stopped).

---

## 10. Task breakdown (proposed `TASKBOARD.md` rows)

At most 2 workers at a time. Each task gets its own spec before it starts.

| ID | Title | Owner | Scope | Deps |
| --- | --- | --- | --- | --- |
| TS.4 | Spec pass: module catalog (13), hotkey inventory, per-module settings schemas pulled from `main`; update `TASKBOARD.md` kept-modules list to 13 | Orchestrator | `docs/specs/`, `TASKBOARD.md` | — |
| TS.5 | **Visual identity assets**: 25 Bold Industrial Stencil SVGs + app icon (upstream PowerToys icon + `app_icon_tape.svg` overlay) built via `build_icons.py` into Smooth Stencil `icons@2x.png`/`icons@1x.png` + `icons.json` (incl. `color_picker_accent` slot 25) + `PowerToys.Settings.ico`; **done & committed**. Remaining: OFL font TTFs + `NOTICE.md` | Antigravity (icons done), Orchestrator (`NOTICE.md`/fonts) | `src/settings-ui/SettingsUI/Resources/`, `NOTICE.md` | TS.4 |
| TS.6 | **Refactor + pure core**: split `main.cpp`; `JsonDoc`, `ModuleCatalog`, `Hotkey`, `GridLayout`, `SoundSynth`, module-settings writer; tests | Worker B | `src/settings-ui/` | TS.4 |
| TS.7 | **Runner `WM_COPYDATA` channel** → `dispatch_received_json` | Worker A | `src/runner/` | TS.4 |
| TS.8 | **UI**: Theme/Fonts/IconAtlas/CRT, `SoundPlayer` + sound hooks, status grid (toggle, context menu, drag-swap, keyboard), shortcut ledger (capture, conflicts), module pages (schema renderer) | Worker B | `src/settings-ui/` | TS.5, TS.6, TS.7 |
| TS.9 | Integration review: wire projects, x64 Debug/Release builds, all tests, manual smoke checklist (§9) | Orchestrator | `PowerToys.slnx`, `x64/` | TS.8 |

TS.8 is the largest piece. If it is too much for one worker run, split it into TS.8a (theme + grid) and TS.8b (ledger + module pages).

---

## 11. Owner decisions (2026-12-21)

| # | Question | Decision |
| --- | --- | --- |
| 1 | Module count | **13 modules** (README roster). Peek, PowerRename and Image Resizer have managed or XAML UIs upstream, so each needs its own native port phase, to be added to the taskboard in TS.4. |
| 2 | Light mode | **Dark only.** |
| 3 | Colour scheme | **Open.** Decided after the iconography is approved (end of TS.5). |
| 4 | Fonts | **Embed** Share Tech Mono and VT323 (OFL). |
| 5 | Not-installed tiles | **Shown**, marked NOT INSTALLED. |
| 6 | Sound | **Yes**, synthesized in code with no audio assets (§2.7). On by default, with mute and volume. |
| 7 | Colour scheme | **Overseer** (locked; dark only, drop Phosphor Green / Amber switcher). |
| 8 | CRT scanlines | **Off / removed** (clean crisp surface). |
| 9 | Icon pipeline & render mode | **Programmatic Bold Industrial Stencil SVGs** (`src/settings-ui/SettingsUI/Resources/svg/` + `build_icons.py`), rasterized as **Smooth Stencil** anti-aliased alpha atlases (`icons@2x.png`/`icons@1x.png`, linear filtering). |
| 10 | Icon revisions (v2) | `color_picker`: continuous-line spoid + separate **blue** droplet accent layer (slot `25`). `shortcut_guide`: `[Shift]` over `[C][A]` + `+` + large `?`. `awake`: forcibly-open bloodshot eye with lid clamps. `mouse_without_borders`: thinner T-connector + bigger mouse. `peek`: simple viewfinder brackets + file card (no eye). |
