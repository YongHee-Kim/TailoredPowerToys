# PowerToys customisation handoff

2026-12-20 · Yonghee Kim

## Summary

PowerToys can now be built with only selected features. The work is **uncommitted** and tested only for features that don't need .NET.

- **Goal:** personalise PowerToys. The first step is to make feature-by-feature builds easy.
- **Repository:** `E:\Depot\TailoredPowerToys` ([YongHee-Kim/TailoredPowerToys](https://github.com/YongHee-Kim/TailoredPowerToys)), branch `main` at `956d36375`.
- **On disk now:** a 13-feature x64 Debug build in `x64\Debug`, and the generated `PowerToys.custom.slnx` (ignored by git).

## Decisions to review

- [ ] **Which features do you want to keep?** This decides which tools you need to install.
- [ ] **Why avoid C#, if you still want to?** Memory use, startup time, install size and language preference lead to different next steps.
- [ ] **Keep the `Settings` app?** Keeping it needs the .NET SDK. Without it, you edit JSON by hand.
- [ ] **Should a custom build turn on its selected features by default?** Recommended if you drop `Settings`. Not built yet.
- [ ] **Commit the current changes?** They sit on `main`; a separate branch is safer.

## What changed

A new script builds the runner plus the features you name, and the runner skips the ones left out.

| File | Change |
| --- | --- |
| `tools\build\build-features.ps1` | New. Picks projects, writes a trimmed solution, builds it |
| `tools\build\build-features.cmd` | New. Wrapper for `cmd.exe` |
| `src\runner\powertoy_module.cpp` and `.h` | New `is_left_out_of_build` check before loading a module |
| `src\runner\UnitTests\ModuleLoadingTests.cpp` | One new test for that check |
| `tools\build\BUILD-GUIDELINES.md` | New section on building some features |
| `.gitignore` | Ignores `PowerToys.custom.slnx` |

- **Feature list:** read from `PowerToys.slnx`. Each folder in `src\modules` is a feature; each mouse utility and `Settings` count separately. Test and sample projects are left out.
- **Dependencies:** project references are followed. The solution's build-order links from the runner to modules are dropped, so unselected modules aren't pulled in.
- **Skipping modules:** the script writes `PowerToys.FeatureSelection.txt` next to `PowerToys.exe`. Only when that file exists does the runner skip a missing module without a popup.

## Build and run

Run these from the repository root.

```powershell
.\tools\build\build-features.ps1 -List
.\tools\build\build-features.ps1 -Features AlwaysOnTop,CropAndLock /p:SkipLongPathsCheck=true
.\tools\build\build-features.ps1 -Features ZoomIt -GenerateOnly   # then open PowerToys.custom.slnx
```

This machine lacks three things:

| Missing | Effect | Fix |
| --- | --- | --- |
| Visual Studio UWP C++ tools | PowerRename fails to restore | Add the components in `.vsconfig` with the Visual Studio Installer |
| .NET SDK 11.0.101 (exact version) | No C# feature builds, including `Settings` | Install that version |
| Long path support (off) | Build stops unless the check is skipped | Run `tools\build\setup-dev-environment.ps1` elevated, or keep the `/p:` flag |

A native-only build log still prints ".NET SDK was not found"; the build succeeds regardless. Build logs are in `artifacts\logs\PowerToys.custom`.

To run, quit any installed PowerToys and start `x64\Debug\PowerToys.exe`. It shares settings in `%LOCALAPPDATA%\Microsoft\PowerToys` with an installed copy. Building a feature does not turn it on. Without `Settings`, set it under `enabled` in `settings.json`:

| Feature name for the build | Key in `settings.json` | On by default |
| --- | --- | --- |
| alwaysontop | `AlwaysOnTop` | Yes |
| cmdNotFound | `CmdNotFound` | Yes |
| FindMyMouse | `FindMyMouse` | Yes |
| MouseHighlighter | `MouseHighlighter` | Yes |
| powerrename | `PowerRename` | Yes |
| AltWindowCycle | `AltWindowCycle` | No |
| AutoHideCursor | `AutoHideCursor` | No |
| CropAndLock | `CropAndLock` | No |
| CursorWrap | `CursorWrap` | No |
| GrabAndMove | `GrabAndMove` | No |
| MouseButtonLock | `MouseButtonLock` | No |
| MousePointerCrosshairs | `MousePointerCrosshairs` | No |
| NewPlus | `NewPlus` | No |
| ZoomIt | `ZoomIt` | No |

The installer still expects the full solution. Old outputs are not removed, so delete `x64` for a clean subset.

## Tested and not tested

13 features that don't need .NET build together with 0 errors. Nothing has been run as an app yet.

| Check | Result |
| --- | --- |
| Build of all native features except PowerRename, x64 Debug | 0 errors; 6 compiler-option warnings from ZoomIt |
| Build with PowerRename | Fails on missing UWP tools, also when restored on its own |
| Runner unit tests | 61 of 63 pass, including all module loading tests |
| 2 failing tests in `SettingsCliTests.cpp` | `AtomicSavePreservesUnicodeContentsAndDestinationSecurity`, `AtomicSaveRetriesUnassignableOwnerWithoutDroppingAclOrLabel`. That code is unchanged; not rerun without the changes |
| Generated solution for all features, and for `Settings`, FancyZones, Command Palette | Generated; C# not compiled |
| Release, ARM64, opening in Visual Studio, launching PowerToys | Not tested |

## Next steps

1. Choose the features you want, then install only the tools they need.
2. Build them and launch `PowerToys.exe`. Check that each one works and no load popup appears, especially in a Release build.
3. Commit on a new branch. If you open a pull request, [AGENTS.md](AGENTS.md) requires you to write its description yourself.
4. Turn selected features on by default, if you want that.
5. Start the personal changes to the features you kept.

## C# versus native code

C# is not essential to the runner, but many features depend on it. Outside tests the source is roughly 500,000 lines of C# and 250,000 of C++, with no Rust.

| Group | Features |
| --- | --- |
| All C++ | Always On Top, Alt Window Cycle, Crop And Lock, Grab And Move, New+, PowerRename, ZoomIt, Command Not Found, mouse utilities except Mouse Jump |
| C++ core with C# parts | FancyZones, Keyboard Manager, Workspaces, Quick Accent, Image Resizer, File Locksmith, Screen Ruler, Light Switch |
| Mostly C# | Command Palette, PowerToys Run, Peek, Color Picker, PowerDisplay, Mouse Without Borders, Advanced Paste, Text Extractor, Awake, Shortcut Guide, Hosts, Environment Variables, Registry Preview, File Explorer add-ons, Settings |

- **C++** can replace C# for UI too, as PowerRename shows. Rewriting a large app such as Settings is a big job.
- **Rust** fits best as a separate program started by a small C++ module, because the runner expects a [C++ class](src/modules/interface/powertoy_module_interface.h).
- **Recommendation:** keep working C# you don't need to change. Write new features in C++ or Rust.
