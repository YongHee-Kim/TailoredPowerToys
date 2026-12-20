# Sound Effects Registry

Every sound in Tailored PowerToys is synthesized at runtime by the shared sound library (`SoundSynth` / `SoundPlayer`). There are no audio files. **Any SFX added or changed must be recorded here.** Each entry lists the note(s) or chord (scientific pitch + Hz; A4 = 440 Hz, equal temperament), the waveform/envelope sketch, the length and the trigger point. Reviews reject SFX that are not in this registry.

Notation: `X → Y` = sequential notes; `X + Y` = played together (chord/dyad); offsets are note start times from the beginning of the sound.

## Display Toggle (`DisplayToggle`, Phase 12)
Source: the owner's Rust `src/sound.rs`. Sine voices, each note starts at the listed offset. Port must match these pitches and timings.

| SFX | Notes / chord | Timing (start s, duration s) | Character | Trigger point |
|---|---|---|---|---|
| Switched → Second Screen | C4 (261.63) → G4 (392.00): rising perfect fifth (Do → Sol) | (0.00, 0.38), (0.11, 0.56) | sine chime | Switch verified as Second Screen (overlay `✔ SWITCHED`, blue) |
| Switched → PC Screen | G4 (392.00) → C4 (261.63): falling perfect fifth (Sol → Do) | (0.00, 0.38), (0.11, 0.56) | sine chime | Switch verified as PC Screen (overlay `✔ SWITCHED`, green) |
| Switched → Extend | C4 (261.63) → E4 (329.63) → G4 (392.00): rising C-major arpeggio | (0.00, 0.30), (0.09, 0.30), (0.18, 0.56) | sine chime | Switch verified as Extend (violet) |
| Switched → Duplicate | C4 (261.63) → C5 (523.25): octave leap (Do → Do′) | (0.00, 0.38), (0.11, 0.56) | sine chime | Switch verified as Duplicate (orange) |
| Switch failed | Bb2 (116.54) + E3 (164.81): tritone dyad, hit twice | (0.00, 0.20) ×2 voices, (0.24, 0.30) ×2 voices | low, dissonant double buzz | 10 s give-up (overlay `✖ FAILED TO SWITCH TO …`, red) |

## Settings GUI v2 (planned, `TS.6`/`TS.8`)
Source: `docs/specs/settings-gui-v2-plan.md` §2.7. Most of these are sweeps or noise rather than tuned notes; the nearest pitch is given for reference. Update this table with exact recipes when `TS.6` lands.

| SFX | Notes / pitch | Character | Length | Trigger point |
|---|---|---|---|---|
| Tile ON | relay click + square sweep A4 (440) → A5 (880): rising octave | bit-crushed blip | ~100 ms | Status-grid tile toggled on by user |
| Tile OFF | relay click + square sweep E5 (659) → A3 (220) | low-passed falling blip | ~120 ms | Status-grid tile toggled off by user |
| Hover tick | ~2 kHz (≈ B6/C7) tick | very quiet, ≤1 per 60 ms | ~12 ms | Pointer enters a tile / menu item |
| Context menu open | noise swish + ~1.2 kHz (≈ D6) chirp | filtered | ~50 ms | Context menu opens |
| Drag pick-up | ~120 Hz (≈ B2) sine thunk + click | — | ~60 ms | Tile drag starts |
| Drop / swap | two relay clicks, 30 ms apart | unpitched | ~70 ms | Tile dropped / swapped |
| Shortcut capture start | three rising terminal beeps (TBD pitches) | square | ~180 ms | Ledger row enters capture mode |
| Shortcut saved | two-note major third (TBD root) | chime | ~160 ms | New hotkey saved |
| Cancel / clear | short descending square (TBD) | — | ~80 ms | Capture cancelled / binding cleared |
| Error / conflict | A2 (110) square buzz + tremolo | buzzy | ~250 ms | Hotkey conflict / save failure |
| Boot splash | CRT hum swell + typing tick per char | — | ~600 ms | Splash shown (only if enabled) |
