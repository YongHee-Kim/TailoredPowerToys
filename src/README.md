# TailoredPowerToys source code

| Folder | Contents |
| --- | --- |
| [`runner`](runner) | `PowerToys.exe`: tray icon, hotkeys, loads the module DLLs |
| [`settings-ui`](settings-ui) | `PowerToys.Settings.exe`: the settings window, native C++ with Dear ImGui |
| [`modules`](modules) | One folder per module. Each has a DLL that the runner loads, and most have their own executable |
| [`common`](common) | Shared libraries: logging, settings, sound, themes, updates, utilities |
| [`ActionRunner`](ActionRunner) | Helper executable for the runner |
| [`PackageIdentity`](PackageIdentity) | Sparse MSIX package ([readme](PackageIdentity/readme.md)) |
