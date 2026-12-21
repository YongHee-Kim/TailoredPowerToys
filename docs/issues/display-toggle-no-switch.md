# Display Toggle hotkey does not switch displays (Win+P works)

- **Status:** Resolved (2026-12-21)
- **Logged:** 2026-12-21
- **Module:** `src/modules/DisplayToggle`

## Symptom

Pressing the Display Toggle hotkey does nothing to the second display: it does not power on, and no switch is attempted. Switching with Win+P works.

## Finding

The switch command is not the cause. The standalone Rust app ([YongHee-Kim/DisplayToggle](https://github.com/YongHee-Kim/DisplayToggle)) still works, and the PowerToys port does the same thing:

- Both run `DisplaySwitch.exe /internal|/external|/extend|/clone` with `CREATE_NO_WINDOW` (Rust: `src/display.rs` `request_switch`; C++: `DisplayToggleLib/DisplayLogic.cpp` `LaunchDisplaySwitch`).
- Both pick the target the same way and use the same verify timing: retries at 3 s and 6.5 s, giving up at 10 s.

What differs is how the switch is started:

- **Rust:** the hotkey runs the exe directly.
- **PowerToys:** the runner catches the hotkey, the module (`DisplayToggleModuleInterface/dllmain.cpp` `spawn_overlay`) starts `PowerToys.DisplayToggle.exe --mode N`, and that exe runs `DisplaySwitch.exe`.

## Resolution

Fixed by classifying the current mode from Windows' own topology (`QueryCurrentTopology()`, `QDC_DATABASE_CURRENT`) in `DisplayToggleLib/DisplayLogic.cpp`. The fallback to output technology is kept. Both choosing the target and confirming the switch use the new reading. Confirmed working by hand on the two-external-monitor desktop; the 8 unit tests pass.

The sections below are the investigation log.

## Update 2026-12-21: running the exe directly fails too

Running `PowerToys.DisplayToggle.exe --mode 1` by hand does not switch either, so the hotkey and module are ruled out. The fault is in the exe.

**Probable root cause:** this machine is a desktop with no built-in panel. Both monitors are external (WMI `VideoOutputTechnology` 10 = DisplayPort, 5 = HDMI). `ClassifyMode` decides "PC screen" versus "second screen" by looking for an internal output technology. With no internal panel, any layout with one active monitor is classed as **Second Screen**. The toggle therefore always chooses `/internal` as the target. On a desktop Windows treats that as the "PC screen only" layout it is usually already in, so nothing happens and the second monitor never wakes. `%TEMP%\display_mode.txt` holds `external`, which fits this.

The Rust app has the same classification, so it would show the same problem on this machine. It probably works where it was tested because that machine is a laptop with a real internal panel.

**Proposed fix:** read Windows' own topology with `QueryDisplayConfig(QDC_DATABASE_CURRENT, ..., &topologyId)`, which returns `DISPLAYCONFIG_TOPOLOGY_INTERNAL`, `EXTERNAL`, `EXTEND` or `CLONE`, the same notion Win+P uses. Use it to classify the current mode instead of the output-technology check.

## Clues

- The module's log folder `%LOCALAPPDATA%\Microsoft\PowerToys\DisplayToggle\ModuleInterface\Logs\v0.0.1` is empty.
- `run_elevated` is `false`, so elevation is ruled out.

## Likely causes

1. The hotkey never reaches the module, or the module is disabled.
2. `PowerToys.DisplayToggle.exe` is not in the folder PowerToys runs from, so starting it fails.

## Next step

Run `PowerToys.DisplayToggle.exe --mode 1` by hand from the folder PowerToys runs from:

- **If the display switches:** the fault is in the hotkey or module. Check the runner log from around a hotkey press.
- **If it doesn't:** the fault is in the exe. Compare it with the Rust version line by line.

## Tried and reverted

Replaced the `DisplaySwitch.exe` launch with `SetDisplayConfig(SDC_APPLY | SDC_TOPOLOGY_*)`, the same Windows display API Win+P uses. Reverted because the switch command is not what's broken.
