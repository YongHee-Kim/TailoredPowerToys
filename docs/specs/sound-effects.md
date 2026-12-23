# Sound Effects Registry (`PowerToys::Sound`)

Authoritative registry for every synthesized sound effect in **TailoredPowerToys**.
All audio is generated at runtime in pure C++23 (`src/common/Sound/SoundSynth.{h,cpp}`) and played via XAudio2 (`src/common/Sound/SoundPlayer.{h,cpp}`). **No audio asset files (`.wav`, `.mp3`, `.ogg`) are committed.**

> **Governance rule (`TASKBOARD.md`):** Every SFX added or modified in any module must be recorded here with its ID, note(s)/chord (scientific pitch + exact Hz), synthesis sketch, duration, and exact trigger point. Code reviews reject sounds absent from this registry.

---

## Display Toggle Chimes (Ported from `YongHee-Kim/DisplayToggle/src/sound.rs`)

Shared timbre: **warm additive-sine electric-piano / bell**
`tone(t) = 1.00 * sin(2πft) + 0.20 * sin(4πft) * exp(-7.5 * t) + 0.06 * sin(6πft) * exp(-13.0 * t)`
Envelope: linear `6 ms` attack, exponential decay `exp(-t / (0.28 * dur))`, linear `12 ms` tail fade-out, peak normalized to **`0.55`**.

| SFX ID | Module | Notes / Chord (Pitch + Hz) | Synthesis / Timing | Total Length | Trigger Point |
| --- | --- | --- | --- | --- | --- |
| `DisplayToggleSecond` | Display Toggle | **C4 → G4** (`261.63 Hz` → `392.00 Hz`) | Ascending fifth bell: `C4` @ `0.00 s` (`380 ms`), `G4` @ `0.11 s` (`560 ms`); additive-sine bell, peak `0.55` | `670 ms` | Overlay `Phase::Succeeded` for `DisplayMode::SecondScreen`, or `--preview second` (`src/modules/DisplayToggle/DisplayToggle/OverlayWindow.cpp`) |
| `DisplayTogglePc` | Display Toggle | **G4 → C4** (`392.00 Hz` → `261.63 Hz`) | Descending fifth bell: `G4` @ `0.00 s` (`380 ms`), `C4` @ `0.11 s` (`560 ms`); additive-sine bell, peak `0.55` | `670 ms` | Overlay `Phase::Succeeded` for `DisplayMode::PcScreen`, or `--preview pc` (`src/modules/DisplayToggle/DisplayToggle/OverlayWindow.cpp`) |
| `DisplayToggleExtend` | Display Toggle | **C4 → E4 → G4** (`261.63 Hz` → `329.63 Hz` → `392.00 Hz`) | Rising major triad arpeggio: `C4` @ `0.00 s` (`300 ms`), `E4` @ `0.09 s` (`300 ms`), `G4` @ `0.18 s` (`560 ms`); additive-sine bell, peak `0.55` | `740 ms` | Overlay `Phase::Succeeded` for `DisplayMode::Extend`, or `--preview extend` (`src/modules/DisplayToggle/DisplayToggle/OverlayWindow.cpp`) |
| `DisplayToggleDuplicate` | Display Toggle | **C4 → C5** (`261.63 Hz` → `523.25 Hz`) | Rising octave bell: `C4` @ `0.00 s` (`380 ms`), `C5` @ `0.11 s` (`560 ms`); additive-sine bell, peak `0.55` | `670 ms` | Overlay `Phase::Succeeded` for `DisplayMode::Duplicate`, or `--preview duplicate` (`src/modules/DisplayToggle/DisplayToggle/OverlayWindow.cpp`) |
| `DisplayToggleFailure` | Display Toggle | **Bb2 + E3 tritone × 2** (`116.54 Hz` + `164.81 Hz`) | Low dissonant double hit: chord @ `0.00 s` (`200 ms`) repeated @ `0.24 s` (`300 ms`); additive-sine bell, peak `0.55` | `540 ms` | Overlay `Phase::Failed` (`DisplaySwitch.exe` launch failure or 10 s verification timeout) (`src/modules/DisplayToggle/DisplayToggle/OverlayWindow.cpp`) |

---

## Settings GUI v2 UI Sounds (from `docs/specs/settings-gui-v2-plan.md` §2.7)

Rendered via `RenderRecipe()` at `48 kHz` mono `float` using deterministic seeded LFSR/xorshift noise, ADSR envelopes, optional pitch sweep, one-pole LP/HP filters, bit-crush / sample-rate hold, tremolo, or short comb echo. Every recipe guarantees mandatory `≥ 2 ms` edge fade-in/out and peak `≤ 1.0`.

| SFX ID | Module | Notes / Pitch (Hz) | Synthesis Sketch | Length | Trigger Point |
| --- | --- | --- | --- | --- | --- |
| `UiTileOn` | Settings GUI v2 | **A4 → A5** (`440.00 Hz` → `880.00 Hz`) | `8 ms` noise relay click + rising square sweep (`bitDepth = 6`, `sampleRateHold = 3`) | `100 ms` | Module switched on (`ToggleModuleSlot` in `src/settings-ui/SettingsUI/App.cpp`) |
| `UiTileOff` | Settings GUI v2 | **E5 → A3** (`659.25 Hz` → `220.00 Hz`) | `8 ms` noise relay click + falling low-passed square sweep (`lowPassHz = 1200`) | `120 ms` | Module switched off (`ToggleModuleSlot` in `src/settings-ui/SettingsUI/App.cpp`) |
| `UiHoverTick` | Settings GUI v2 | **B6** (`1975.53 Hz`) | Very quiet short sine tick (`targetPeak = 0.14`); rate-limited at 1 per 60 ms in UI | `12 ms` | Pointer enters a module row (`Views/ModuleList.cpp`), and in the header menus (`Views/HeaderFooter.cpp`) |
| `UiMenuOpen` | Settings GUI v2 | **D6** (`1174.66 Hz`) + band-limited noise | High-passed noise swish (`highPassHz = 900`, `40 ms`) + short triangle chirp (`1174.66 Hz`) | `50 ms` | Header menus and footer (`HeaderFooter.cpp`), Update dialog (`UpdateModal.cpp`), language or color scheme changed (`App.cpp`) |
| `UiDragPickup` | Settings GUI v2 | **B2** (`123.47 Hz`) | Low sine thunk + `6 ms` noise click | `60 ms` | Module drag starts (`ModuleList.cpp`) |
| `UiDropSwap` | Settings GUI v2 | Unpitched (noise bursts) | Two crisp `10 ms` filtered relay clicks spaced `30 ms` apart | `70 ms` | Module moved or order reset (`App.cpp`) |
| `UiCaptureStart` | Settings GUI v2 | **C5 → E5 → G5** (`523.25` / `659.25` / `783.99 Hz`) | Three short rising square terminal beeps (`50 ms` each, `60 ms` step) | `180 ms` | A shortcut row starts to wait for keys (`StartHotkeyCapture` in `App.cpp`) |
| `UiCaptureSaved` | Settings GUI v2 | **C5 → E5** (`523.25` / `659.25 Hz`) | Two-note major-third confirm chime (`triangle`, slight overlap) | `160 ms` | New shortcut saved, or keymap reset (`App.cpp`) |
| `UiCancel` | Settings GUI v2 | **G4 → D4** (`392.00 Hz` → `293.66 Hz`) | Short descending low-passed square sweep | `80 ms` | Shortcut capture canceled (`App.cpp`, `ShortcutPanel.cpp`) |
| `UiError` | Settings GUI v2 | **A2** (`110.00 Hz`) | Square buzz with `24 Hz` tremolo (`tremoloDepth = 0.65`) | `250 ms` | A setting can't be saved or a file can't be opened, or the module is not installed (`App.cpp`) |
| `UiBootSplash` | Settings GUI v2 | **B1** (`61.74 Hz`) + soft ticks | Slow swelling low sine hum (`lowPassHz = 220`, `600 ms`) + soft seeded ticks | `600 ms` | Optional boot splash when enabled (`App.cpp`, off by default) |

---

## Reference Rules

1. **Sample rate:** `48000 Hz` default mono IEEE-754 `float` (`[-1.0f, 1.0f]`).
2. **Pitch standard:** A4 = `440.0 Hz`, equal temperament (`f = 440 * 2^((midi - 69)/12)`).
3. **Determinism:** Noise generators use fixed explicit seeds so unit tests produce bit-identical buffers across runs.
4. **Idle CPU:** XAudio2 engine stops after `2000 ms` of inactivity and restarts automatically on the next `Play()`.
5. **External changes:** Watched `settings.json` reloads and Runner events are silent — SFX play only for direct user actions or explicit Display Toggle transitions.
